#define _GNU_SOURCE
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <glob.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

#include "sampler.h"

Pulse pulse_data = {.model = "Linux CPU", .peak = -1, .dimm = -1, .cpu_watts = -1};
typedef unsigned long long U;
static char sensor[3][256];
static unsigned ticks;
static char package_power[256];
double pulse_now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}
static int slurp(const char* path, char* s, size_t n) {
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	ssize_t z = read(fd, s, n - 1);
	close(fd);
	if (z <= 0)
		return 0;
	s[z] = 0;
	return (int)z;
}
static int readfile(const char* path, char* s, size_t n) {
	if (!slurp(path, s, n))
		return 0;
	s[strcspn(s, "\n")] = 0;
	return 1;
}
static double number(const char* p) {
	char b[80];
	return readfile(p, b, sizeof b) ? strtod(b, NULL) : -1;
}
static void clean(char* s) {
	for (; *s; s++)
		if (*s < 32 || *s > 126)
			*s = '?';
}
static void trim(char* s) {
	size_t n = strlen(s);
	while (n && isspace((unsigned char)s[n - 1]))
		s[--n] = 0;
}

// Use only the driver API already on the host. Keep PCI IDs as the common
// key because DRM card numbering and NVIDIA device order can differ.
typedef struct nvmlDevice_st* Device;
typedef struct {
	unsigned gpu, memory;
} Utilization;
typedef struct {
	U total, free, used;
} VideoMemory;
// The newer query separates memory the driver reserves, matching what nvidia-smi reports as used.
typedef struct {
	unsigned version;
	U total, reserved, free, used;
} VideoMemory2;
// The latest sample the driver holds for one process.
typedef struct {
	unsigned pid;
	U time; // Microseconds since the epoch
	unsigned gpu, memory, encoder, decoder;
} ProcessSample;
static struct {
	void* lib;
	int (*init)(void);
	int (*shutdown)(void);
	int (*handle)(const char*, Device*);
	int (*temperature)(Device, int, unsigned*);
	int (*utilization)(Device, Utilization*);
	int (*name)(Device, char*, unsigned);
	int (*memory)(Device, VideoMemory*);
	int (*memory2)(Device, VideoMemory2*);
	int (*power)(Device, unsigned*);
	int (*limit)(Device, unsigned*);
	int (*fan)(Device, unsigned*);
	int (*clock)(Device, int, unsigned*);
	int (*lists[2])(Device, unsigned*, void*);
	int (*samples)(Device, ProcessSample*, unsigned*, U);
} nvml;
static struct {
	char busy[256], temp[256], vram[2][256], power[256], pwm[256], freq[256], pci[16];
	Device device;
	U seen; // Time of the newest process sample already used
} sources[PULSE_GPUS];

static void close_nvml(void) {
	nvml.shutdown();
	dlclose(nvml.lib);
}
static int open_nvml(void) {
	static int attempted;
	if (attempted)
		return nvml.lib != NULL;
	attempted = 1;
	const char* disable = getenv("CACHY_PULSE_NO_NVML");
	if (disable && !strcmp(disable, "1"))
		return 0;
	void* lib = dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_LOCAL); // Each distribution has its own folder for it.
	if (!lib)
		return 0;
	nvml.init = dlsym(lib, "nvmlInit_v2");
	nvml.shutdown = dlsym(lib, "nvmlShutdown");
	nvml.handle = dlsym(lib, "nvmlDeviceGetHandleByPciBusId_v2");
	nvml.temperature = dlsym(lib, "nvmlDeviceGetTemperature");
	nvml.utilization = dlsym(lib, "nvmlDeviceGetUtilizationRates");
	nvml.name = dlsym(lib, "nvmlDeviceGetName");
	nvml.memory = dlsym(lib, "nvmlDeviceGetMemoryInfo");
	nvml.memory2 = dlsym(lib, "nvmlDeviceGetMemoryInfo_v2");
	nvml.power = dlsym(lib, "nvmlDeviceGetPowerUsage");
	nvml.limit = dlsym(lib, "nvmlDeviceGetEnforcedPowerLimit");
	nvml.fan = dlsym(lib, "nvmlDeviceGetFanSpeed");
	nvml.clock = dlsym(lib, "nvmlDeviceGetClockInfo");
	nvml.lists[0] = dlsym(lib, "nvmlDeviceGetComputeRunningProcesses_v3");
	nvml.lists[1] = dlsym(lib, "nvmlDeviceGetGraphicsRunningProcesses_v3");
	nvml.samples = dlsym(lib, "nvmlDeviceGetProcessUtilization");
	if (!nvml.init || !nvml.shutdown || !nvml.handle || nvml.init() != 0) {
		dlclose(lib);
		return 0;
	}
	nvml.lib = lib;
	atexit(close_nvml);
	return 1;
}

static void nvidia_card(int i, const char* pci) {
	char b[128] = {0};
	Device device;
	if (open_nvml() && nvml.handle(pci, &device) == 0) {
		sources[i].device = device;
		if (nvml.name && nvml.name(device, b, sizeof b) != 0)
			b[0] = 0;
	}
	if (!b[0]) {
		char info[256];
		snprintf(info, sizeof info, "/proc/driver/nvidia/gpus/%s/information", pci);
		FILE* f = fopen(info, "r");
		if (f) {
			if (fscanf(f, "Model: %127[^\n]", b) != 1)
				b[0] = 0;
			fclose(f);
		}
	}
	clean(b);
	const char* name = b;
	if (!strncmp(name, "NVIDIA ", 7))
		name += 7;
	if (!strncmp(name, "GeForce ", 8))
		name += 8;
	if (*name)
		snprintf(pulse_data.gpus[i].name, 64, "%.63s", name);
}
// First match of a sysfs pattern, or an empty string.
static void first(const char* pattern, char* out, size_t n) {
	glob_t h = {0};
	out[0] = 0;
	if (!glob(pattern, 0, NULL, &h) && strlen(h.gl_pathv[0]) < n)
		strcpy(out, h.gl_pathv[0]);
	globfree(&h);
}
static void discover_gpus(void) {
	glob_t g = {0};
	glob("/sys/class/drm/card[0-9]*/device/vendor", 0, NULL, &g);
	for (int pass = 0; pass < 2; pass++) {
		for (size_t j = 0; j < g.gl_pathc && pulse_data.ngpu < PULSE_GPUS; j++) {
			const char* path = g.gl_pathv[j];
			int id = (int)number(path);
			if ((id == 0x10de) != (pass == 0))
				continue;
			int i = pulse_data.ngpu++;
			const char* name = id == 0x1002   ? "AMD"
			                   : id == 0x10de ? "NVIDIA"
			                   : id == 0x8086 ? "Intel"
			                                  : "GPU";
			strcpy(pulse_data.gpus[i].name, name);
			int prefix = (int)strlen(path) - 6;
			char base[256];
			snprintf(base, sizeof base, "%.*s", prefix, path);
			char* resolved = realpath(base, NULL);
			if (resolved) {
				char* pci = strrchr(resolved, '/');
				if (pci) {
					snprintf(sources[i].pci, sizeof sources[i].pci, "%.15s", pci + 1);
					if (id == 0x10de)
						nvidia_card(i, pci + 1);
				}
				free(resolved);
			}
			char pattern[256];
			snprintf(pattern, sizeof pattern, "%.*sgpu_busy_percent", prefix, path);
			if (!access(pattern, R_OK))
				strcpy(sources[i].busy, pattern);
			const char* memory[] = {"mem_info_vram_used", "mem_info_vram_total"};
			for (int k = 0; k < 2; k++) {
				snprintf(pattern, sizeof pattern, "%.*s%s", prefix, path, memory[k]);
				if (!access(pattern, R_OK))
					strcpy(sources[i].vram[k], pattern);
			}
			snprintf(pattern, sizeof pattern, "%.*shwmon/hwmon*/temp1_input", prefix, path);
			first(pattern, sources[i].temp, sizeof sources[i].temp);
			snprintf(pattern, sizeof pattern, "%.*shwmon/hwmon*/power1_average", prefix, path);
			first(pattern, sources[i].power, sizeof sources[i].power);
			if (!sources[i].power[0]) {
				snprintf(pattern, sizeof pattern, "%.*shwmon/hwmon*/power1_input", prefix, path);
				first(pattern, sources[i].power, sizeof sources[i].power);
			}
			// An integrated adapter reports the whole processor package here, not the graphics core.
			if (sources[i].power[0]) {
				char label[300], text[32] = "";
				snprintf(label, sizeof label, "%.*s_label", (int)(strrchr(sources[i].power, '_') - sources[i].power),
				         sources[i].power);
				if (readfile(label, text, sizeof text) && !strcmp(text, "PPT")) {
					strcpy(package_power, sources[i].power);
					sources[i].power[0] = 0;
				}
			}
			snprintf(pattern, sizeof pattern, "%.*shwmon/hwmon*/pwm1", prefix, path);
			first(pattern, sources[i].pwm, sizeof sources[i].pwm);
			snprintf(pattern, sizeof pattern, "%.*shwmon/hwmon*/freq1_input", prefix, path);
			first(pattern, sources[i].freq, sizeof sources[i].freq);
		}
	}
	globfree(&g);
}
// The process entry gained fields across driver generations. Pick the layout
// whose PIDs all exist once a list is long enough to tell them apart.
static int entry_size(const unsigned char* list, unsigned count) {
	const int sizes[] = {24, 32};
	for (int s = 0; s < 2; s++) {
		unsigned k = 0;
		for (; k < count; k++) {
			unsigned pid;
			char path[40];
			memcpy(&pid, list + k * sizes[s], 4);
			snprintf(path, sizeof path, "/proc/%u", pid);
			if (!pid || access(path, F_OK))
				break;
		}
		if (k == count)
			return sizes[s];
	}
	return 24;
}
static PulseGpuProc* gpu_slot(int index, int pid) {
	for (int j = 0; j < pulse_data.ngpuproc; j++)
		if (pulse_data.gpuprocs[j].pid == pid && pulse_data.gpuprocs[j].gpu == index)
			return &pulse_data.gpuprocs[j];
	if (pulse_data.ngpuproc == PULSE_GPU_PROCS)
		return NULL;
	PulseGpuProc* slot = &pulse_data.gpuprocs[pulse_data.ngpuproc++];
	*slot = (PulseGpuProc){pid, index, -1, -1, -1};
	return slot;
}
// The driver keeps one short sample per process, and programs that take turns
// appear in alternate samples. gpu_average() turns these into a steady figure.
static void gpu_usage(int index, Device d) {
	static ProcessSample list[PULSE_GPU_PROCS];
	unsigned count = PULSE_GPU_PROCS;
	if (!nvml.samples)
		return;
	struct timespec now;
	clock_gettime(CLOCK_REALTIME, &now);
	U recent = (U)now.tv_sec * 1000000 + now.tv_nsec / 1000 - 1000000;
	if (!sources[index].seen || sources[index].seen > recent + 1000000)
		sources[index].seen = recent;
	int result = nvml.samples(d, list, &count, sources[index].seen);
	if (result != 0 && result != 6) // 6: no process was active since the last sample.
		return;
	// The driver refreshes about once a second. Between refreshes the last samples still hold.
	static struct {
		int n, pid[PULSE_GPU_PROCS];
		double busy[PULSE_GPU_PROCS];
	} held[PULSE_GPUS];
	U newest = sources[index].seen;
	int fresh = 0;
	for (unsigned k = 0; !result && k < count && k < PULSE_GPU_PROCS; k++) {
		if (!list[k].pid || list[k].time <= sources[index].seen || list[k].gpu > 100)
			continue;
		if (list[k].time > newest)
			newest = list[k].time;
		held[index].pid[fresh] = (int)list[k].pid;
		held[index].busy[fresh++] = list[k].gpu;
	}
	if (fresh || newest + 1000000 < recent) // Nothing for two seconds: idle.
		held[index].n = fresh;
	sources[index].seen = newest;
	for (int j = 0; j < pulse_data.ngpuproc; j++)
		if (pulse_data.gpuprocs[j].gpu == index)
			pulse_data.gpuprocs[j].busy = 0;
	for (int k = 0; k < held[index].n; k++) {
		PulseGpuProc* slot = held[index].busy[k] > 0 ? gpu_slot(index, held[index].pid[k]) : NULL;
		if (slot && held[index].busy[k] > slot->busy)
			slot->busy = held[index].busy[k];
	}
}
static void gpu_processes(int index, Device d) {
	enum { CAP = PULSE_GPU_PROCS };
	static unsigned char list[CAP * 32];
	static int size;
	for (int kind = 0; kind < 2; kind++) {
		unsigned count = CAP;
		if (!nvml.lists[kind])
			continue;
		memset(list, 0, sizeof list);
		if (nvml.lists[kind](d, &count, list) != 0 || count > CAP)
			continue;
		if (!size && count > 1)
			size = entry_size(list, count);
		int step = size ? size : 24;
		for (unsigned k = 0; k < count; k++) {
			unsigned pid;
			U used;
			memcpy(&pid, list + k * step, 4);
			memcpy(&used, list + k * step + 8, 8);
			double mib = used == ~0ULL ? -1 : used / 1048576.;
			PulseGpuProc* slot = gpu_slot(index, (int)pid);
			if (slot && mib > slot->mib)
				slot->mib = mib;
		}
	}
}
// Other drivers publish running time per engine for every open DRM client in
// /proc/PID/fdinfo. Only programs of the same user can be read without privileges.
enum { ENGINES = 10, CLIENTS = 512 };
static const char* engine_names[ENGINES] = {"gfx",    "render", "compute", "dma",  "copy",
                                            "enc", "dec",    "video",   "jpeg", "video-enhance"};
typedef struct {
	int gpu, pid, fd;
	U id, engine[ENGINES]; // Nanoseconds
	double mib;
} Client;
static int parse_client(char* text, Client* c) {
	char pci[16] = "";
	int identified = 0;
	c->gpu = -1;
	c->mib = -1;
	memset(c->engine, 0, sizeof c->engine);
	char* save;
	for (char* line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char* v = strchr(line, ':');
		if (!v || strncmp(line, "drm-", 4))
			continue;
		*v++ = 0;
		v += strspn(v, " \t");
		if (!strcmp(line, "drm-pdev"))
			snprintf(pci, sizeof pci, "%.15s", v);
		else if (!strcmp(line, "drm-client-id")) {
			c->id = strtoull(v, NULL, 10);
			identified = 1;
		} else if (!strcmp(line, "drm-memory-vram") || (c->mib < 0 && !strcmp(line, "drm-resident-vram"))) {
			char* unit;
			double n = strtod(v, &unit);
			c->mib = strstr(unit, "MiB") ? n : strstr(unit, "KiB") ? n / 1024 : n / 1048576;
		} else if (!strncmp(line, "drm-engine-", 11))
			for (int e = 0; e < ENGINES; e++)
				if (!strcmp(line + 11, engine_names[e]))
					c->engine[e] = strtoull(v, NULL, 10);
	}
	for (int i = 0; i < pulse_data.ngpu; i++)
		if (*pci && !sources[i].device && !strcmp(sources[i].pci, pci))
			c->gpu = i;
	return identified && c->gpu >= 0;
}
static int read_client(int pid, int fd, Client* c) {
	char path[64], b[4096];
	snprintf(path, sizeof path, "/proc/%d/fdinfo/%d", pid, fd);
	c->pid = pid;
	c->fd = fd;
	return slurp(path, b, sizeof b) && parse_client(b, c);
}
static int add_client(Client* list, int n, const Client* c) {
	for (int k = 0; k < n; k++)
		if (list[k].id == c->id && list[k].gpu == c->gpu) // Duplicated or passed descriptor
			return n;
	if (n < CLIENTS)
		list[n++] = *c;
	return n;
}
static void drm_processes(void) {
	static Client before[CLIENTS], now[CLIENTS];
	static int known;
	static double then;
	int n = 0, wanted = 0;
	for (int i = 0; i < pulse_data.ngpu; i++)
		wanted |= !sources[i].device && sources[i].pci[0];
	if (!wanted)
		return;
	double t = pulse_now(), dt = then ? t - then : 0;
	Client c;
	if (ticks % 5 == 0) { // Looking through every descriptor is the costly part.
		DIR* proc = opendir("/proc");
		struct dirent *p, *f;
		while (proc && (p = readdir(proc))) {
			char path[300], target[64];
			if (!isdigit((unsigned char)p->d_name[0]))
				continue;
			snprintf(path, sizeof path, "/proc/%s/fd", p->d_name);
			DIR* d = opendir(path);
			while (d && (f = readdir(d))) {
				ssize_t z = readlinkat(dirfd(d), f->d_name, target, sizeof target);
				if (z > 9 && !memcmp(target, "/dev/dri/", 9) && read_client(atoi(p->d_name), atoi(f->d_name), &c))
					n = add_client(now, n, &c);
			}
			if (d)
				closedir(d);
		}
		if (proc)
			closedir(proc);
	} else
		for (int k = 0; k < known; k++)
			if (read_client(before[k].pid, before[k].fd, &c))
				n = add_client(now, n, &c);
	for (int k = 0; k < n; k++) {
		if (now[k].pid < 0)
			continue;
		double mib = 0, engine[ENGINES] = {0}, busy = 0;
		int pid = now[k].pid, gpu = now[k].gpu;
		for (int j = k; j < n; j++) {
			if (now[j].pid != pid || now[j].gpu != gpu)
				continue;
			mib += now[j].mib > 0 ? now[j].mib : 0;
			for (int o = 0; o < known; o++)
				if (before[o].id == now[j].id && before[o].gpu == gpu)
					for (int e = 0; e < ENGINES; e++)
						if (now[j].engine[e] > before[o].engine[e] && dt > 0)
							engine[e] += (now[j].engine[e] - before[o].engine[e]) / dt / 1e7;
			if (j > k)
				now[j].pid = -pid; // Counted here
		}
		for (int e = 0; e < ENGINES; e++)
			busy = engine[e] > busy ? engine[e] : busy;
		// Most programs open every adapter without using it.
		int listed = 0;
		for (int e = 0; e < ENGINES; e++)
			listed |= now[k].engine[e] > 0;
		PulseGpuProc* slot = listed || busy > 0 || mib >= 1 ? gpu_slot(gpu, pid) : NULL;
		if (slot) {
			slot->mib = mib;
			slot->busy = busy > 100 ? 100 : busy;
		}
	}
	for (int k = 0; k < n; k++)
		now[k].pid = abs(now[k].pid);
	memcpy(before, now, n * sizeof *now);
	known = n;
	then = t;
}
static void gpu_average(const PulseGpuProc* old, int n) {
	static double then;
	double t = pulse_now(), blend = then ? 1 - exp(-(t - then) / 5) : 1;
	then = t;
	for (int i = 0; i < pulse_data.ngpuproc; i++) {
		PulseGpuProc* p = &pulse_data.gpuprocs[i];
		double from = 0; // A program that was not listed was not busy.
		for (int j = 0; j < n; j++)
			if (old[j].pid == p->pid && old[j].gpu == p->gpu && old[j].busy > 0)
				from = old[j].busy;
		p->now = p->busy;
		if (p->busy >= 0)
			p->busy = from + (p->busy - from) * blend;
	}
}
static void sample_gpus(void) {
	static PulseGpuProc old[PULSE_GPU_PROCS];
	int nold = pulse_data.ngpuproc;
	memcpy(old, pulse_data.gpuprocs, nold * sizeof *old);
	pulse_data.ngpuproc = 0;
	for (int i = 0; i < pulse_data.ngpu; i++) {
		PulseGpu* g = &pulse_data.gpus[i];
		g->busy = g->temp = g->mem_used = g->mem_total = g->power = g->power_limit = g->fan = g->clock = -1;
		Device d = sources[i].device;
		if (d) {
			unsigned t;
			Utilization u;
			VideoMemory m;
			if (nvml.temperature && nvml.temperature(d, 0, &t) == 0)
				g->temp = t;
			if (nvml.utilization && nvml.utilization(d, &u) == 0)
				g->busy = u.gpu;
			VideoMemory2 m2 = {.version = (unsigned)sizeof m2 | 2u << 24};
			if (nvml.memory2 && nvml.memory2(d, &m2) == 0) {
				g->mem_used = m2.used / 1048576.;
				g->mem_total = m2.total / 1048576.;
			} else if (nvml.memory && nvml.memory(d, &m) == 0) {
				g->mem_used = m.used / 1048576.;
				g->mem_total = m.total / 1048576.;
			}
			if (nvml.power && nvml.power(d, &t) == 0)
				g->power = t / 1000.;
			if (nvml.limit && nvml.limit(d, &t) == 0)
				g->power_limit = t / 1000.;
			if (nvml.fan && nvml.fan(d, &t) == 0)
				g->fan = t;
			if (nvml.clock && nvml.clock(d, 0, &t) == 0)
				g->clock = t;
			gpu_processes(i, d);
			gpu_usage(i, d);
		}
		if (g->busy < 0 && sources[i].busy[0])
			g->busy = number(sources[i].busy);
		if (g->temp < 0 && sources[i].temp[0]) {
			double t = number(sources[i].temp);
			if (t >= 0)
				g->temp = t / 1000;
		}
		if (g->mem_total < 0 && sources[i].vram[1][0]) {
			double used = number(sources[i].vram[0]), total = number(sources[i].vram[1]);
			if (used >= 0 && total > 0) {
				g->mem_used = used / 1048576;
				g->mem_total = total / 1048576;
			}
		}
		if (g->power < 0 && sources[i].power[0]) {
			double w = number(sources[i].power);
			if (w >= 0)
				g->power = w / 1e6;
		}
		if (g->fan < 0 && sources[i].pwm[0]) {
			double pwm = number(sources[i].pwm);
			if (pwm >= 0)
				g->fan = pwm * 100 / 255;
		}
		if (g->clock < 0 && sources[i].freq[0]) {
			double hz = number(sources[i].freq);
			if (hz >= 0)
				g->clock = hz / 1e6;
		}
		if (g->busy > 100)
			g->busy = -1;
		memmove(g->hist, g->hist + 1, (PULSE_HISTORY - 1) * sizeof(double));
		g->hist[PULSE_HISTORY - 1] = g->busy;
	}
	drm_processes();
	gpu_average(old, nold);
}

// Every hwmon reading plus the graphics values that only the NVIDIA library reports.
static struct {
	char path[200];
	double scale;
	int gpu;    // 1-based index for values taken from pulse_data.gpus
	char field; // t, p or f
} sensor_src[PULSE_SENSORS];
static PulseSensor* add_sensor(const char* chip, const char* label, char kind) {
	if (pulse_data.nsensor >= PULSE_SENSORS)
		return NULL;
	PulseSensor* s = &pulse_data.sensors[pulse_data.nsensor++];
	snprintf(s->chip, sizeof s->chip, "%s", chip);
	snprintf(s->label, sizeof s->label, "%s", label);
	clean(s->chip);
	clean(s->label);
	s->kind = kind;
	s->value = s->low = s->high = s->warn = s->crit = -1;
	return s;
}
typedef struct {
	char dir[64], raw[48], nice[56];
	int rank, number, gpu;
} Chip;
static int chip_order(const void* a, const void* b) {
	const Chip *x = a, *y = b;
	return x->rank != y->rank ? x->rank - y->rank : x->number - y->number;
}
static void hwmon_chip(const Chip* c) {
	static const struct {
		const char *prefix, *suffix, *label;
		char kind;
		double scale;
	} kinds[] = {{"temp", "_input", "Temperature", 't', 1e-3}, {"fan", "_input", "Fan", 'f', 1},
	             {"in", "_input", "Voltage", 'v', 1e-3},       {"power", "_input", "Power", 'p', 1e-6},
	             {"power", "_average", "Power", 'p', 1e-6},    {"curr", "_input", "Current", 'c', 1e-3},
	             {"freq", "_input", "Frequency", 'q', 1e-6}};
	for (size_t k = 0; k < sizeof kinds / sizeof *kinds; k++) {
		char pattern[160], b[64];
		snprintf(pattern, sizeof pattern, "%s/%s[0-9]*%s", c->dir, kinds[k].prefix, kinds[k].suffix);
		glob_t g = {0};
		if (glob(pattern, 0, NULL, &g)) {
			globfree(&g);
			continue;
		}
		for (size_t i = 0; i < g.gl_pathc; i++) {
			const char* path = g.gl_pathv[i];
			if (strlen(path) >= sizeof sensor_src[0].path)
				continue;
			char stem[200];
			snprintf(stem, sizeof stem, "%.*s", (int)(strlen(path) - strlen(kinds[k].suffix)), path);
			if (k == 4) { // Skip an average that duplicates an instantaneous reading.
				char twin[220];
				snprintf(twin, sizeof twin, "%s_input", stem);
				if (!access(twin, F_OK))
					continue;
			}
			char file[220], label[40];
			snprintf(file, sizeof file, "%s_label", stem);
			if (!readfile(file, label, sizeof label)) {
				if (g.gl_pathc > 1)
					snprintf(label, sizeof label, "%s %s", kinds[k].label,
					         strrchr(stem, '/') + 1 + strlen(kinds[k].prefix));
				else
					strcpy(label, kinds[k].label);
			}
			if (!strcmp(label, "PPT"))
				strcpy(label, "Package power (PPT)");
			int at = pulse_data.nsensor;
			PulseSensor* s = add_sensor(c->nice, label, kinds[k].kind);
			if (!s)
				break;
			strcpy(sensor_src[at].path, path);
			sensor_src[at].scale = kinds[k].scale;
			s->dimm = !strcmp(c->raw, "spd5118") || !strcmp(c->raw, "jc42");
			if (kinds[k].kind == 't') {
				const char* limits[] = {"_max", "_crit"};
				for (int j = 0; j < 2; j++) {
					snprintf(file, sizeof file, "%s%s", stem, limits[j]);
					double v = readfile(file, b, sizeof b) ? strtod(b, NULL) / 1000 : -1;
					if (v > 0 && v < 200)
						*(j ? &s->crit : &s->warn) = v;
				}
			}
		}
		globfree(&g);
	}
}
static void discover_sensors(void) {
	static const struct {
		const char *prefix, *nice;
		int rank;
	} known[] = {{"k10temp", "Processor", 0},       {"coretemp", "Processor", 0},
	             {"zenpower", "Processor", 0},      {"spd5118", "Memory module", 1},
	             {"jc42", "Memory module", 1},      {"amdgpu", "AMD graphics", 3},
	             {"i915", "Intel graphics", 3},     {"xe", "Intel graphics", 3},
	             {"nvme", "NVMe drive", 4},         {"drivetemp", "Drive", 4},
	             {"acpitz", "Mainboard ACPI", 5},   {"nct", "Mainboard", 5},
	             {"it87", "Mainboard", 5},          {"asus", "Mainboard", 5},
	             {"r8169", "Ethernet adapter", 6},  {"igc", "Ethernet adapter", 6},
	             {"mt79", "Wi-Fi adapter", 6},      {"iwlwifi", "Wi-Fi adapter", 6},
	             {"prom21_xhci", "Chipset USB", 7}};
	static Chip chips[64];
	int n = 0;
	glob_t g = {0};
	glob("/sys/class/hwmon/hwmon[0-9]*", 0, NULL, &g);
	for (size_t i = 0; i < g.gl_pathc && n < 60; i++) {
		Chip* c = &chips[n];
		memset(c, 0, sizeof *c);
		if (strlen(g.gl_pathv[i]) >= sizeof c->dir)
			continue;
		strcpy(c->dir, g.gl_pathv[i]);
		char file[96];
		snprintf(file, sizeof file, "%s/name", c->dir);
		if (!readfile(file, c->raw, sizeof c->raw))
			continue;
		c->number = atoi(c->dir + strlen("/sys/class/hwmon/hwmon"));
		c->rank = 8;
		strcpy(c->nice, c->raw);
		for (size_t k = 0; k < sizeof known / sizeof *known; k++)
			if (!strncmp(c->raw, known[k].prefix, strlen(known[k].prefix))) {
				strcpy(c->nice, known[k].nice);
				c->rank = known[k].rank;
				break;
			}
		n++;
	}
	globfree(&g);
	for (int i = 0; i < pulse_data.ngpu && n < 64; i++)
		if (sources[i].device) {
			Chip* c = &chips[n++];
			memset(c, 0, sizeof *c);
			c->rank = 2;
			c->number = i;
			c->gpu = i + 1;
			snprintf(c->nice, sizeof c->nice, "%.40s graphics", pulse_data.gpus[i].name);
		}
	qsort(chips, n, sizeof *chips, chip_order);
	for (int i = 0; i < n; i++) {
		Chip* c = &chips[i];
		int same = 0, ordinal = 0;
		for (int j = 0; j < n; j++)
			if (!chips[j].gpu && !c->gpu && !strcmp(chips[j].raw, c->raw)) {
				same++;
				if (j <= i)
					ordinal++;
			}
		char name[56], model[48] = {0}, file[96];
		snprintf(file, sizeof file, "%s/device/model", c->dir);
		if (!c->gpu && !strncmp(c->raw, "nvme", 4) && readfile(file, model, sizeof model))
			trim(model);
		if (c->gpu)
			strcpy(name, c->nice);
		else if (model[0])
			snprintf(name, sizeof name, "%s, %.36s", c->nice, model);
		else if (same > 1)
			snprintf(name, sizeof name, "%.40s %d", c->nice, ordinal);
		else
			strcpy(name, c->nice);
		strcpy(c->nice, name);
		if (!c->gpu) {
			hwmon_chip(c);
			continue;
		}
		const struct {
			const char* label;
			char kind, field;
		} values[] = {{"Temperature", 't', 't'}, {"Power", 'p', 'p'}, {"Fan", '%', 'f'}};
		for (int k = 0; k < 3; k++) {
			int at = pulse_data.nsensor;
			if (!add_sensor(c->nice, values[k].label, values[k].kind))
				break;
			sensor_src[at].gpu = c->gpu;
			sensor_src[at].field = values[k].field;
		}
	}
}
static void sample_sensors(void) {
	pulse_data.dimm = -1;
	for (int i = 0; i < pulse_data.nsensor; i++) {
		PulseSensor* s = &pulse_data.sensors[i];
		double v = -1;
		if (sensor_src[i].gpu) {
			const PulseGpu* g = &pulse_data.gpus[sensor_src[i].gpu - 1];
			v = sensor_src[i].field == 't' ? g->temp : sensor_src[i].field == 'p' ? g->power : g->fan;
		} else {
			char b[80];
			if (readfile(sensor_src[i].path, b, sizeof b))
				v = strtod(b, NULL) * sensor_src[i].scale;
		}
		s->value = v;
		if (v < 0)
			continue;
		if (s->low < 0 || v < s->low)
			s->low = v;
		if (v > s->high)
			s->high = v;
		if (s->dimm && v > pulse_data.dimm)
			pulse_data.dimm = v;
	}
}

static void discover(void) {
	struct utsname sys;
	uname(&sys);
	clean(sys.release);
	clean(sys.nodename);
	strcpy(pulse_data.kernel, sys.release);
	strcpy(pulse_data.hostname, sys.nodename);
	readfile("/proc/sys/kernel/random/boot_id", pulse_data.boot_id, sizeof pulse_data.boot_id);
	FILE* f = fopen("/proc/cpuinfo", "r");
	char b[512], s[256];
	if (f) {
		while (fgets(b, sizeof b, f))
			if (sscanf(b, "model name : %99[^\n]", pulse_data.model) == 1)
				break;
		fclose(f);
	}
	clean(pulse_data.model);
	glob_t g = {0};
	int best = 0;
	glob("/sys/class/hwmon/hwmon*/temp*_label", 0, NULL, &g);
	for (size_t i = 0; i < g.gl_pathc; i++) {
		char* p = g.gl_pathv[i];
		if (!readfile(p, s, sizeof s))
			continue;
		int rank = !strcmp(s, "Tctl") ? 3 : !strcmp(s, "Package id 0") ? 2 : !strcmp(s, "Tdie");
		int k = rank > best ? 0 : !strcmp(s, "Tccd1") ? 1 : !strcmp(s, "Tccd2") ? 2 : -1;
		if (k < 0)
			continue;
		if (!k)
			best = rank;
		snprintf(sensor[k], 256, "%.*sinput", (int)strlen(p) - 5, p);
	}
	globfree(&g);
	discover_gpus();
	discover_sensors();
}
typedef struct {
	U total, idle;
} Cpu;
typedef struct {
	Cpu cpu[PULSE_CPUS + 1];
	U split[4];
	U rx, tx, rd, wr;
	U net[PULSE_NETS][2], disk[PULSE_DISKS][3];
	double time;
} Sample;
static Sample last;
static double delta(U a, U b, double t) {
	return a >= b && t > 0 ? (a - b) / t : 0;
}
static void sample_mounts(void) {
	static const char* kinds[] = {"ext4", "ext3", "ext2", "btrfs",    "xfs",   "f2fs", "vfat",
	                              "exfat", "ntfs", "ntfs3", "fuseblk", "zfs", "bcachefs"};
	FILE* f = fopen("/proc/self/mounts", "r");
	char b[1024], dev[256], path[512], fs[64];
	int n = 0;
	while (f && fgets(b, sizeof b, f) && n < PULSE_MOUNTS) {
		if (sscanf(b, "%255s %511s %63s", dev, path, fs) != 3 || strncmp(dev, "/dev/", 5))
			continue;
		int ok = 0;
		for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++)
			ok |= !strcmp(fs, kinds[i]);
		for (int i = 0; i < n; i++) // Subvolumes share one pool. Keep the first mount of each device.
			ok &= strcmp(pulse_data.mounts[i].dev, dev + 5) != 0;
		if (!ok)
			continue;
		char *w = path, *r = path; // Decode octal escapes such as \040 for a space.
		while (*r) {
			if (r[0] == '\\' && isdigit((unsigned char)r[1]) && isdigit((unsigned char)r[2]) &&
			    isdigit((unsigned char)r[3])) {
				*w++ = (char)((r[1] - '0') * 64 + (r[2] - '0') * 8 + (r[3] - '0'));
				r += 4;
			} else
				*w++ = *r++;
		}
		*w = 0;
		struct statvfs v;
		if (statvfs(path, &v) || !v.f_blocks)
			continue;
		PulseMount* m = &pulse_data.mounts[n++];
		snprintf(m->dev, sizeof m->dev, "%.47s", dev + 5);
		snprintf(m->path, sizeof m->path, "%.79s", path);
		snprintf(m->fs, sizeof m->fs, "%.11s", fs);
		m->total = (double)v.f_blocks * v.f_frsize / 1073741824;
		m->free = (double)v.f_bavail * v.f_frsize / 1073741824;
	}
	if (f)
		fclose(f);
	pulse_data.nmount = n;
}
static void sample_addresses(void) {
	struct ifaddrs* list = NULL;
	if (getifaddrs(&list))
		return;
	for (int i = 0; i < pulse_data.nnet; i++)
		pulse_data.nets[i].addr[0] = 0;
	for (struct ifaddrs* a = list; a; a = a->ifa_next) {
		if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET)
			continue;
		for (int i = 0; i < pulse_data.nnet; i++)
			if (!strcmp(pulse_data.nets[i].name, a->ifa_name))
				inet_ntop(AF_INET, &((struct sockaddr_in*)a->ifa_addr)->sin_addr, pulse_data.nets[i].addr,
				          sizeof pulse_data.nets[i].addr);
	}
	freeifaddrs(list);
}
static void sample(void) {
	static Sample a;
	memset(&a, 0, sizeof a);
	a.time = pulse_now();
	double dt = last.time ? a.time - last.time : 0;
	char b[512], name[64];
	FILE* f = fopen("/proc/stat", "r");
	pulse_data.threads = 0;
	while (f && fgets(b, sizeof b, f) && !strncmp(b, "cpu", 3)) {
		U u, n, s, id, w, irq, soft, steal;
		if (sscanf(b, "%63s %llu %llu %llu %llu %llu %llu %llu %llu", name, &u, &n, &s, &id, &w, &irq, &soft,
		           &steal) != 9)
			continue;
		int k = name[3] ? ++pulse_data.threads : 0;
		if (k > PULSE_CPUS) {
			pulse_data.threads = PULSE_CPUS;
			break;
		}
		Cpu c = {u + n + s + id + w + irq + soft + steal, id + w}, old = last.cpu[k];
		a.cpu[k] = c;
		pulse_data.busy[k] = 0;
		if (old.total && c.total > old.total && c.idle >= old.idle &&
		    c.idle - old.idle <= c.total - old.total)
			pulse_data.busy[k] = 100. * (1. - (double)(c.idle - old.idle) / (c.total - old.total));
		if (!k) {
			U parts[4] = {u + n, s + irq + soft, w, steal};
			for (int i = 0; i < 4; i++) {
				a.split[i] = parts[i];
				pulse_data.split[i] = old.total && c.total > old.total && parts[i] >= last.split[i]
				                          ? 100. * (parts[i] - last.split[i]) / (c.total - old.total)
				                          : 0;
			}
		}
	}
	if (f)
		fclose(f);
	f = fopen("/proc/cpuinfo", "r");
	double sum = 0, mhz, top = 0;
	int num = 0, cpu = -1;
	while (f && fgets(b, sizeof b, f)) {
		if (sscanf(b, "processor : %d", &cpu) == 1)
			continue;
		if (sscanf(b, "cpu MHz : %lf", &mhz) == 1) {
			sum += mhz;
			num++;
			if (mhz > top)
				top = mhz;
			if (cpu >= 0 && cpu < PULSE_CPUS)
				pulse_data.mhz[cpu + 1] = mhz;
		}
	}
	if (f)
		fclose(f);
	pulse_data.ghz = num ? sum / num / 1000 : 0;
	pulse_data.ghz_max = top / 1000;
	for (int i = 0; i < 3; i++) {
		double v = number(sensor[i]);
		pulse_data.temps[i] = v < 0 ? -1 : v / 1000;
	}
	if (pulse_data.temps[0] > pulse_data.peak)
		pulse_data.peak = pulse_data.temps[0];
	sample_gpus();
	sample_sensors();
	double watts = package_power[0] ? number(package_power) : -1;
	pulse_data.cpu_watts = watts <= 0 ? -1 : watts / 1e6; // The driver reports 0 when asked again too soon.
	f = fopen("/proc/meminfo", "r");
	double avail = 0, freeSwap = 0, v, buffers = 0, cached = 0, reclaim = 0;
	while (f && fgets(b, sizeof b, f))
		if (sscanf(b, "%63s %lf", name, &v) == 2) {
			v /= 1048576;
			if (!strcmp(name, "MemTotal:"))
				pulse_data.ram = v;
			if (!strcmp(name, "MemFree:"))
				pulse_data.memfree = v;
			if (!strcmp(name, "MemAvailable:"))
				avail = v;
			if (!strcmp(name, "Buffers:"))
				buffers = v;
			if (!strcmp(name, "Cached:"))
				cached = v;
			if (!strcmp(name, "SReclaimable:"))
				reclaim = v;
			if (!strcmp(name, "Shmem:"))
				pulse_data.shmem = v;
			if (!strcmp(name, "Dirty:"))
				pulse_data.dirty = v;
			if (!strcmp(name, "SwapTotal:"))
				pulse_data.swap = v;
			if (!strcmp(name, "SwapFree:"))
				freeSwap = v;
		}
	if (f)
		fclose(f);
	pulse_data.used = pulse_data.ram - avail;
	pulse_data.cache = buffers + cached + reclaim - pulse_data.shmem;
	if (pulse_data.cache < 0)
		pulse_data.cache = 0;
	pulse_data.swused = pulse_data.swap - freeSwap;
	pulse_data.zram_data = pulse_data.zram_used = 0;
	glob_t z = {0};
	if (!glob("/sys/block/zram*/mm_stat", 0, NULL, &z))
		for (size_t i = 0; i < z.gl_pathc; i++) {
			double orig, compressed, held;
			if (readfile(z.gl_pathv[i], b, sizeof b) && sscanf(b, "%lf %lf %lf", &orig, &compressed, &held) == 3) {
				pulse_data.zram_data += orig / 1073741824;
				pulse_data.zram_used += held / 1073741824;
			}
		}
	globfree(&z);
	f = fopen("/proc/net/dev", "r");
	int seen[PULSE_NETS] = {0};
	while (f && fgets(b, sizeof b, f)) {
		U rx, tx;
		if (sscanf(b, " %63[^:]: %llu %*s %*s %*s %*s %*s %*s %*s %llu", name, &rx, &tx) != 3)
			continue;
		char p[128];
		snprintf(p, sizeof p, "/sys/class/net/%s/device", name);
		int physical = !access(p, F_OK);
		if (physical) {
			a.rx += rx;
			a.tx += tx;
		}
		static const char* tunnels[] = {"wg", "tun", "tap", "tailscale", "zt"};
		int tunnel = 0;
		for (size_t i = 0; i < sizeof tunnels / sizeof *tunnels; i++)
			tunnel |= !strncmp(name, tunnels[i], strlen(tunnels[i]));
		if ((!physical && !tunnel) || strlen(name) >= sizeof pulse_data.nets[0].name)
			continue;
		int k = 0;
		while (k < pulse_data.nnet && strcmp(pulse_data.nets[k].name, name))
			k++;
		if (k == PULSE_NETS)
			continue;
		PulseNet* n = &pulse_data.nets[k];
		int fresh = k == pulse_data.nnet;
		if (fresh) {
			memset(n, 0, sizeof *n);
			strcpy(n->name, name);
			pulse_data.nnet++;
		}
		seen[k] = 1;
		a.net[k][0] = rx;
		a.net[k][1] = tx;
		n->rx = fresh ? 0 : delta(rx, last.net[k][0], dt);
		n->tx = fresh ? 0 : delta(tx, last.net[k][1], dt);
		n->rx_total = (double)rx;
		n->tx_total = (double)tx;
		char state[32] = {0};
		snprintf(p, sizeof p, "/sys/class/net/%s/operstate", name);
		readfile(p, state, sizeof state);
		n->up = !strcmp(state, "up") || (tunnel && !strcmp(state, "unknown"));
		snprintf(p, sizeof p, "/sys/class/net/%s/speed", name);
		n->speed = n->up ? (int)number(p) : -1;
	}
	if (f)
		fclose(f);
	for (int k = 0; k < pulse_data.nnet; k++)
		if (!seen[k]) {
			pulse_data.nets[k].up = 0;
			pulse_data.nets[k].rx = pulse_data.nets[k].tx = 0;
			a.net[k][0] = last.net[k][0];
			a.net[k][1] = last.net[k][1];
		}
	if (ticks % 8 == 0)
		sample_addresses();
	f = fopen("/proc/diskstats", "r");
	while (f && fgets(b, sizeof b, f)) {
		U r, w, busy;
		if (sscanf(b, "%*d %*d %63s %*s %*s %llu %*s %*s %*s %llu %*s %*s %llu", name, &r, &w, &busy) != 4)
			continue;
		char p[128];
		snprintf(p, sizeof p, "/sys/block/%s/device", name);
		if (access(p, F_OK) || strlen(name) >= sizeof pulse_data.disks[0].name)
			continue;
		a.rd += r * 512;
		a.wr += w * 512;
		int k = 0;
		while (k < pulse_data.ndisk && strcmp(pulse_data.disks[k].name, name))
			k++;
		if (k == PULSE_DISKS)
			continue;
		PulseDisk* d = &pulse_data.disks[k];
		int fresh = k == pulse_data.ndisk;
		if (fresh) {
			memset(d, 0, sizeof *d);
			strcpy(d->name, name);
			snprintf(p, sizeof p, "/sys/block/%s/device/model", name);
			if (readfile(p, d->model, sizeof d->model)) {
				trim(d->model);
				clean(d->model);
			}
			snprintf(p, sizeof p, "/sys/block/%s/size", name);
			d->size = number(p) * 512 / 1073741824;
			pulse_data.ndisk++;
		}
		a.disk[k][0] = r * 512;
		a.disk[k][1] = w * 512;
		a.disk[k][2] = busy;
		d->rd = fresh ? 0 : delta(a.disk[k][0], last.disk[k][0], dt);
		d->wr = fresh ? 0 : delta(a.disk[k][1], last.disk[k][1], dt);
		d->busy = fresh ? 0 : delta(busy, last.disk[k][2], dt) / 10;
		if (d->busy > 100)
			d->busy = 100;
	}
	if (f)
		fclose(f);
	pulse_data.rates[0] = delta(a.rx, last.rx, dt);
	pulse_data.rates[1] = delta(a.tx, last.tx, dt);
	pulse_data.rates[2] = delta(a.rd, last.rd, dt);
	pulse_data.rates[3] = delta(a.wr, last.wr, dt);
	struct statvfs fs;
	if (!statvfs("/", &fs))
		pulse_data.rootfree = (double)fs.f_bavail * fs.f_frsize / 1073741824;
	if (ticks % 5 == 0)
		sample_mounts();
	pulse_data.up = number("/proc/uptime");
	readfile("/proc/loadavg", pulse_data.load, sizeof pulse_data.load);
	sscanf(pulse_data.load, "%lf %*s %*s %d/%d", &pulse_data.load1, &pulse_data.running, &pulse_data.tasks);
	char* end = pulse_data.load;
	for (int i = 0; i < 3 && end; i++) {
		end = strchr(end, ' ');
		if (end && i == 2)
			*end = 0;
		else if (end)
			end++;
	}
	for (int i = 0; i < 3; i++) {
		const char* paths[] = {"/proc/pressure/cpu", "/proc/pressure/memory", "/proc/pressure/io"};
		pulse_data.pressure[i] = pulse_data.pressure_full[i] = -1;
		pulse_data.pressure_long[i][0] = pulse_data.pressure_long[i][1] = -1;
		if (slurp(paths[i], b, sizeof b)) {
			sscanf(b, "some avg10=%lf avg60=%lf avg300=%lf", &pulse_data.pressure[i], &pulse_data.pressure_long[i][0],
			       &pulse_data.pressure_long[i][1]);
			const char* full = strstr(b, "full avg10=");
			if (full)
				sscanf(full, "full avg10=%lf", &pulse_data.pressure_full[i]);
		}
	}
	if (last.time) {
		for (int i = 0; i < 4; i++) {
			memmove(pulse_data.hist[i], pulse_data.hist[i] + 1, (PULSE_HISTORY - 1) * sizeof(double));
			pulse_data.hist[i][PULSE_HISTORY - 1] = i == 0   ? pulse_data.temps[0]
			                                        : i == 1 ? pulse_data.busy[0]
			                                        : i == 2 ? pulse_data.rates[0] + pulse_data.rates[1]
			                                                 : pulse_data.rates[2] + pulse_data.rates[3];
		}
	}
	pulse_groups();
	last = a;
	ticks++;
}

// Keep counters separate so each frontend can sort visible processes independently.
typedef struct {
	int pid;
	U start, ticks, rd, wr, wait;
	char io;
} Counter;
static Counter* previous;
static double pt;
static int pidcmp(const void* a, const void* b) {
	return ((const Counter*)a)->pid - ((const Counter*)b)->pid;
}
// Nanoseconds the threads of a process spent queued for a CPU.
static U run_delay(int pid) {
	char path[80], b[96];
	snprintf(path, sizeof path, "/proc/%d/task", pid);
	DIR* d = opendir(path);
	if (!d)
		return 0;
	U sum = 0;
	struct dirent* e;
	while ((e = readdir(d))) {
		U ran, waited;
		if (!isdigit(e->d_name[0]))
			continue;
		snprintf(path, sizeof path, "/proc/%d/task/%.12s/schedstat", pid, e->d_name);
		if (readfile(path, b, sizeof b) && sscanf(b, "%llu %llu", &ran, &waited) == 2)
			sum += waited;
	}
	closedir(d);
	return sum;
}
void pulse_processes(int level) {
	if (!level) {
		free(previous);
		previous = NULL;
		free(pulse_data.procs);
		pulse_data.procs = NULL;
		pulse_data.np = 0;
		return;
	}
	DIR* d = opendir("/proc");
	if (!d)
		return;
	struct dirent* e;
	Counter* counters = NULL;
	PulseProc* list = NULL;
	int n = 0, cap = 0;
	double t = pulse_now(), hz = sysconf(_SC_CLK_TCK), pages = sysconf(_SC_PAGESIZE) / 1048576.;
	while ((e = readdir(d))) {
		if (!isdigit(e->d_name[0]))
			continue;
		PulseProc p = {.pid = atoi(e->d_name), .rd = -1, .wr = -1, .gpu_mib = -1, .group = -1, .wait = -1};
		Counter c = {.pid = p.pid};
		long rss;
		char path[80], b[4096];
		snprintf(path, sizeof path, "/proc/%d/stat", p.pid);
		if (!readfile(path, b, sizeof b))
			continue;
		char *r = strrchr(b, ')'), *l = strchr(b, '(');
		if (!r || !l || r <= l)
			continue;
		*r = 0;
		snprintf(p.name, sizeof p.name, "%.31s", l + 1);
		clean(p.name);
		U ut, st;
		if (sscanf(r + 1,
		           " %c %d %*s %*s %*s %*s %*s %*s %*s %*s %*s %llu %llu %*s %*s %*s %d %d %*s %llu %*s %ld",
		           &p.state, &p.ppid, &ut, &st, &p.nice, &p.threads, &c.start, &rss) != 8)
			continue;
		c.ticks = ut + st;
		p.start = c.start;
		p.seconds = c.ticks / hz;
		p.mib = rss * pages;
		p.kernel = p.pid == 2 || p.ppid == 2;
		struct stat owner;
		snprintf(path, sizeof path, "/proc/%d", p.pid);
		p.uid = stat(path, &owner) ? -1 : (int)owner.st_uid;
		Counter* old = pulse_data.np ? bsearch(&c, previous, pulse_data.np, sizeof c, pidcmp) : NULL;
		if (old && old->start != c.start)
			old = NULL;
		if (old)
			p.pct = 100 * delta(c.ticks, old->ticks, t - pt) / hz;
		else if (previous && t > pt) // Started since the last reading, so all of its time falls in between.
			p.pct = 100 * c.ticks / (t - pt) / hz;
		if (!p.kernel)
			p.group = pulse_group_of(p.pid);
		if (level > 1) {
			c.wait = run_delay(p.pid);
			if (old && old->wait)
				p.wait = delta(c.wait, old->wait, t - pt) / 1e7;
		}
		if (level > 1 && !p.kernel) {
			snprintf(path, sizeof path, "/proc/%d/io", p.pid);
			if (slurp(path, b, sizeof b)) {
				const char *rd = strstr(b, "\nread_bytes:"), *wr = strstr(b, "\nwrite_bytes:");
				if (rd && wr) {
					c.rd = strtoull(rd + 12, NULL, 10);
					c.wr = strtoull(wr + 13, NULL, 10);
					c.io = 1;
					if (old && old->io) {
						p.rd = delta(c.rd, old->rd, t - pt);
						p.wr = delta(c.wr, old->wr, t - pt);
					}
				}
			}
		}
		for (int i = 0; i < pulse_data.ngpuproc; i++)
			if (pulse_data.gpuprocs[i].pid == p.pid && pulse_data.gpuprocs[i].mib > p.gpu_mib)
				p.gpu_mib = pulse_data.gpuprocs[i].mib;
		if (n == cap) {
			cap = cap ? cap * 2 : 128;
			Counter* next = realloc(counters, cap * sizeof c);
			if (!next)
				break;
			counters = next;
			PulseProc* tmp = realloc(list, cap * sizeof p);
			if (!tmp)
				break;
			list = tmp;
		}
		counters[n] = c;
		list[n++] = p;
	}
	closedir(d);
	if (n)
		qsort(counters, n, sizeof(Counter), pidcmp);
	free(previous);
	previous = counters;
	free(pulse_data.procs);
	pulse_data.procs = list;
	pulse_data.np = n;
	pt = t;
}
int pulse_cmdline(int pid, char* out, size_t size) {
	char path[48];
	snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
	int n = slurp(path, out, size);
	while (n && !out[n - 1])
		n--;
	for (int i = 0; i < n; i++)
		if (!out[i] || (unsigned char)out[i] < 32)
			out[i] = ' ';
	out[n] = 0;
	return n > 0;
}
unsigned long long pulse_proc_start(int pid) {
	char path[48], b[4096];
	snprintf(path, sizeof path, "/proc/%d/stat", pid);
	if (!readfile(path, b, sizeof b))
		return 0;
	char* r = strrchr(b, ')');
	U start = 0;
	if (!r || sscanf(r + 1, " %*c %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %llu",
	                 &start) != 1)
		return 0;
	return start;
}
void pulse_init(void) {
	discover();
	sample();
}
void pulse_tick(int processes) {
	sample();
	if (processes || previous || pulse_data.procs)
		pulse_processes(processes);
}
