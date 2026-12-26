#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "sampler.h"

// One file per day of samples. Older files beyond KEEP are removed when a recording starts.
enum { ROTATE = 86400, KEEP = 30 };
static int fd = -1, lines;
static char file[600], folder[512];

const char* pulse_rec_dir(void) {
	static char dir[512];
	const char *override = getenv("CACHY_PULSE_STATE"), *state = getenv("XDG_STATE_HOME"),
	           *home = getenv("HOME");
	if (override && *override)
		snprintf(dir, sizeof dir, "%s", override);
	else if (state && *state)
		snprintf(dir, sizeof dir, "%s/cachy-pulse", state);
	else
		snprintf(dir, sizeof dir, "%s/.local/state/cachy-pulse", home ? home : ".");
	return dir;
}
const char* pulse_rec_path(void) {
	return fd < 0 ? "" : file;
}
static int put(const char* fmt, ...) {
	char b[2048];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	if (n < 0 || n >= (int)sizeof b)
		return -1;
	return write(fd, b, n) == n ? 0 : -1;
}
static int makedirs(const char* path) {
	char b[512];
	snprintf(b, sizeof b, "%s", path);
	for (char* p = b + 1; *p; p++)
		if (*p == '/') {
			*p = 0;
			mkdir(b, 0755);
			*p = '/';
		}
	return mkdir(b, 0755) && errno != EEXIST ? -1 : 0;
}
static int newest_first(const void* a, const void* b) {
	return strcmp(*(char* const*)b, *(char* const*)a);
}
static void prune(void) {
	DIR* d = opendir(folder);
	if (!d)
		return;
	char* names[512];
	int n = 0;
	struct dirent* e;
	while ((e = readdir(d)) && n < 512) {
		size_t len = strlen(e->d_name);
		if (!strncmp(e->d_name, "pulse-", 6) && len > 4 && !strcmp(e->d_name + len - 4, ".csv"))
			names[n++] = strdup(e->d_name);
	}
	closedir(d);
	qsort(names, n, sizeof *names, newest_first); // Names start with the date, so text order is age order.
	for (int i = 0; i < n; i++) {
		if (i >= KEEP - 1) {
			char path[800];
			snprintf(path, sizeof path, "%s/%s", folder, names[i]);
			unlink(path);
		}
		free(names[i]);
	}
}
static int open_file(void) {
	time_t now = time(NULL);
	char stamp[32];
	strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", localtime(&now));
	snprintf(file, sizeof file, "%s/pulse-%s-%.8s.csv", folder, stamp, pulse_data.boot_id);
	fd = open(file, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
	if (fd < 0)
		return -1;
	lines = 0;
	put("# cachy-pulse recording 1\n# boot_id=%s\n# host=%s\n# kernel=%s\n# cpu=%s\n", pulse_data.boot_id,
	    pulse_data.hostname, pulse_data.kernel, pulse_data.model);
	for (int i = 0; i < pulse_data.ngpu; i++)
		put("# gpu%d=%s\n", i, pulse_data.gpus[i].name);
	put("time,epoch,cpu_c,ccd1_c,ccd2_c,cpu_pct,load1,ghz,mem_used_gib,mem_avail_gib,swap_used_gib,"
	    "psi_cpu,psi_mem,psi_io,dimm_c,cpu_w");
	for (int i = 0; i < pulse_data.ngpu; i++)
		put(",gpu%d_c,gpu%d_pct,gpu%d_w,gpu%d_vram_mib", i, i, i, i);
	put(",net_rx,net_tx,disk_rd,disk_wr,top_cpu,top_cpu_pct,top_mem,top_mem_mib,stall_cpu_by,stall_cpu_by_pct,stall_cpu_held_pct,stall_mem_by,stall_mem_by_pct,"
	    "stall_io_by,stall_io_by_pct\n");
	return fdatasync(fd);
}
int pulse_rec_start(const char* dir) {
	if (fd >= 0)
		return 0;
	snprintf(folder, sizeof folder, "%s", dir && *dir ? dir : pulse_rec_dir());
	if (makedirs(folder))
		return -1;
	prune();
	return open_file();
}
// Append one value, or leave the field empty when the reading is unavailable.
static int field(char* b, int at, int size, double v, int digits) {
	if (at < 0 || at >= size - 32)
		return -1;
	if (v < 0)
		return at + snprintf(b + at, size - at, ",");
	return at + snprintf(b + at, size - at, ",%.*f", digits, v);
}
int pulse_rec_write(void) {
	if (fd < 0)
		return -1;
	if (lines >= ROTATE) {
		pulse_rec_stop("rotate");
		if (open_file())
			return -1;
	}
	const Pulse* s = &pulse_data;
	char b[2048], stamp[32];
	time_t now = time(NULL);
	strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", localtime(&now));
	int n = snprintf(b, sizeof b, "%s,%lld", stamp, (long long)now), size = sizeof b;
	const double head[] = {s->temps[0], s->temps[1], s->temps[2], s->busy[0]};
	for (int i = 0; i < 4; i++)
		n = field(b, n, size, head[i], 1);
	n = field(b, n, size, s->load1, 2);
	n = field(b, n, size, s->ghz, 2);
	n = field(b, n, size, s->used, 2);
	n = field(b, n, size, s->ram - s->used, 2);
	n = field(b, n, size, s->swused, 2);
	for (int i = 0; i < 3; i++)
		n = field(b, n, size, s->pressure[i], 2);
	n = field(b, n, size, s->dimm, 1);
	n = field(b, n, size, s->cpu_watts, 1);
	for (int i = 0; i < s->ngpu; i++) {
		const PulseGpu* g = &s->gpus[i];
		n = field(b, n, size, g->temp, 0);
		n = field(b, n, size, g->busy, 0);
		n = field(b, n, size, g->power, 1);
		n = field(b, n, size, g->mem_used, 0);
	}
	for (int i = 0; i < 4; i++)
		n = field(b, n, size, s->rates[i], 0);
	const PulseProc *cpu = NULL, *mem = NULL;
	for (int i = 0; i < s->np; i++) {
		if (!cpu || s->procs[i].pct > cpu->pct)
			cpu = &s->procs[i];
		if (!mem || s->procs[i].mib > mem->mib)
			mem = &s->procs[i];
	}
	const PulseProc* top[] = {cpu, mem};
	for (int i = 0; i < 2 && n > 0 && n < size - 64; i++) {
		char name[32] = "";
		if (top[i])
			strcpy(name, top[i]->name);
		for (char* c = name; *c; c++)
			if (*c == ',' || *c == '"')
				*c = '_';
		n += snprintf(b + n, size - n, ",%s", name);
		n = field(b, n, size, top[i] ? (i ? top[i]->mib : top[i]->pct) : -1, i ? 0 : 1);
	}
	for (int k = 0; k < 3 && n > 0 && n < size - 128; k++) {
		int i = pulse_blame(&pulse_data, k);
		char name[56] = "";
		if (i >= 0)
			strcpy(name, s->groups[i].name);
		for (char* c = name; *c; c++)
			if (*c == ',' || *c == '"')
				*c = '_';
		n += snprintf(b + n, size - n, ",%s", name);
		n = field(b, n, size, i < 0 ? -1 : s->groups[i].stall[k], 1);
		if (!k)
			n = field(b, n, size, i < 0 ? -1 : s->groups[i].throttled, 0);
	}
	if (n < 0 || n >= size - 1)
		return -1;
	b[n++] = '\n';
	if (write(fd, b, n) != n)
		return -1;
	lines++;
	// The last line must survive a hard reset, so flush it through to the device now.
	return fdatasync(fd);
}
void pulse_rec_stop(const char* reason) {
	if (fd < 0)
		return;
	put("# end %s\n", reason && *reason ? reason : "stop");
	fdatasync(fd);
	close(fd);
	fd = -1;
}
