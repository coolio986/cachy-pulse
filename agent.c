// Sends this machine's readings to a Cachy Pulse window on another one. Started over SSH, see wire.h.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "sampler.h"
#include "wire.h"

typedef struct {
	int pid;
	unsigned long long start;
	char name[32];
} Known;
static Known* known; // Programs whose command line was sent, sorted by PID.
static int nknown;
static int users[256], nusers;
static int every = 1, level = 1, paused;
static int read_only; // Set by the key that started it, see agent-setup.sh. The window cannot change it.

static void put(const void* data, size_t n) {
	if (n && fwrite(data, 1, n, stdout) != n)
		exit(1);
}
static void head(uint32_t type, size_t size) {
	WireHead h = {.type = type, .size = (uint32_t)size};
	memcpy(h.magic, WIRE_MAGIC, 4);
	put(&h, sizeof h);
}
static int by_pid(const void* a, const void* b) {
	return ((const Known*)a)->pid - ((const Known*)b)->pid;
}
static void send_user(int uid) {
	if (uid < 0)
		return;
	for (int i = 0; i < nusers; i++)
		if (users[i] == uid)
			return;
	if (nusers < 256)
		users[nusers++] = uid;
	const struct passwd* p = getpwuid((uid_t)uid);
	if (!p)
		return;
	int32_t id = uid;
	head(WIRE_USER, sizeof id + strlen(p->pw_name));
	put(&id, sizeof id);
	put(p->pw_name, strlen(p->pw_name));
}
static void send_names(void) {
	Known* now = calloc(pulse_data.np + 1, sizeof *now);
	if (!now)
		return;
	int n = 0;
	for (int i = 0; i < pulse_data.np; i++) {
		const PulseProc* p = &pulse_data.procs[i];
		send_user(p->uid);
		if (p->kernel)
			continue;
		Known k = {.pid = p->pid, .start = p->start};
		memcpy(k.name, p->name, sizeof k.name);
		const Known* old = nknown ? bsearch(&k, known, nknown, sizeof k, by_pid) : NULL;
		now[n++] = k;
		// A new name usually means that the process started another program.
		if (old && old->start == k.start && !strcmp(old->name, k.name))
			continue;
		char text[4096];
		if (!pulse_cmdline(k.pid, text, sizeof text))
			text[0] = 0;
		int32_t pid = k.pid;
		uint64_t start = k.start;
		head(WIRE_COMMAND, sizeof pid + sizeof start + strlen(text));
		put(&pid, sizeof pid);
		put(&start, sizeof start);
		put(text, strlen(text));
	}
	qsort(now, n, sizeof *now, by_pid);
	free(known);
	known = now;
	nknown = n;
}
static void send_sample(void) {
	static Pulse s;
	s = pulse_data;
	s.procs = NULL;
	s.groups = NULL;
	size_t procs = s.np * sizeof(PulseProc), groups = s.ngroup * sizeof(PulseGroup);
	head(WIRE_SAMPLE, sizeof s + procs + groups);
	put(&s, sizeof s);
	put(pulse_data.procs, procs);
	put(pulse_data.groups, groups);
}
static void send_signal(int pid, unsigned long long start, int sig) {
	int32_t result = EINVAL;
	if (read_only)
		result = EPERM;
	else if (pid > 1 && (sig == SIGTERM || sig == SIGKILL || sig == SIGSTOP || sig == SIGCONT))
		result = !start || pulse_proc_start(pid) != start ? -1 : kill(pid, sig) ? errno : 0;
	head(WIRE_SIGNALLED, sizeof result);
	put(&result, sizeof result);
}
// Probes run beside the readings, so a slow one never holds them up.
enum { PROBES = 8, PROBE_SECONDS = 90, PROBE_BYTES = 1 << 20 };
typedef struct {
	int pid, fd;
	char name[32], *text;
	size_t used;
	double until;
} Probe;
static Probe probes[PROBES];

static int probe_name(const char* s) {
	size_t n = strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789-");
	return n && n < sizeof probes[0].name && !s[n];
}
static void answer(const char* name, int result, const char* text, size_t size) {
	int32_t code = result;
	char id[32] = "";
	snprintf(id, sizeof id, "%s", name);
	head(WIRE_PROBE, sizeof code + sizeof id + size);
	put(&code, sizeof code);
	put(id, sizeof id);
	put(text, size);
}
static void send_probes(void) {
	char path[4096], list[4096] = "";
	size_t used = 0;
	const char* home = getenv("HOME");
	snprintf(path, sizeof path, "%s/" WIRE_PROBES_DIR, home ? home : "");
	DIR* d = opendir(path);
	for (struct dirent* e; d && (e = readdir(d));) {
		if (!probe_name(e->d_name) || used > sizeof list - 80)
			continue;
		char file[4400], version[24] = "";
		snprintf(file, sizeof file, "%s/%s.version", path, e->d_name);
		FILE* f = fopen(file, "re");
		if (f) {
			if (!fgets(version, sizeof version, f))
				version[0] = 0;
			version[strcspn(version, "\n")] = 0;
			fclose(f);
		}
		used += snprintf(list + used, sizeof list - used, "%s %s\n", e->d_name, version);
	}
	if (d)
		closedir(d);
	head(WIRE_PROBES, used);
	put(list, used);
}
static void start_probe(const char* name) {
	if (!probe_name(name))
		return;
	Probe* p = NULL;
	for (int i = 0; i < PROBES; i++) {
		if (probes[i].pid && !strcmp(probes[i].name, name))
			return; // Its answer is on the way.
		if (!probes[i].pid)
			p = &probes[i];
	}
	char path[4400];
	const char* home = getenv("HOME");
	snprintf(path, sizeof path, "%s/" WIRE_PROBES_DIR "/%s", home ? home : "", name);
	int ends[2];
	if (access(path, X_OK))
		return answer(name, WIRE_PROBE_MISSING, "", 0);
	if (!p || pipe2(ends, O_CLOEXEC))
		return answer(name, WIRE_PROBE_BROKEN, "", 0);
	int pid = fork();
	if (!pid) {
		setpgid(0, 0);
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		int none = open("/dev/null", O_RDWR);
		if (none < 0 || dup2(none, 0) < 0 || dup2(ends[1], 1) < 0 || dup2(none, 2) < 0)
			_exit(126);
		if (nice(10) == -1) {
		} // Being less polite is no reason to give up.
		execl(path, name, (char*)NULL);
		_exit(127);
	}
	close(ends[1]);
	if (pid < 0) {
		close(ends[0]);
		return answer(name, WIRE_PROBE_BROKEN, "", 0);
	}
	setpgid(pid, pid);
	*p = (Probe){.pid = pid, .fd = ends[0], .until = pulse_now() + PROBE_SECONDS};
	snprintf(p->name, sizeof p->name, "%s", name);
}
static void end_probe(Probe* p, int result) {
	int status = 0;
	kill(-p->pid, SIGKILL); // It has closed its output, so whatever is left of it is of no use.
	close(p->fd);
	while (waitpid(p->pid, &status, 0) < 0 && errno == EINTR) {
	}
	if (!result)
		result = WIFEXITED(status) ? WEXITSTATUS(status) : WIRE_PROBE_BROKEN;
	answer(p->name, result, p->text, result ? 0 : p->used);
	free(p->text);
	*p = (Probe){0};
}
static void read_probe(Probe* p) {
	char* more = realloc(p->text, p->used + 65536);
	if (!more)
		return end_probe(p, WIRE_PROBE_BROKEN);
	p->text = more;
	ssize_t got = read(p->fd, p->text + p->used, 65536);
	if (got < 0 && errno == EINTR)
		return;
	if (got > 0) {
		p->used += got;
		if (p->used > PROBE_BYTES)
			end_probe(p, WIRE_PROBE_LARGE);
		return;
	}
	// The process ends right after it closes its output. Killing it earlier would hide its result.
	for (int i = 0; i < 100; i++) {
		siginfo_t ended = {0};
		if (waitid(P_PID, p->pid, &ended, WEXITED | WNOHANG | WNOWAIT) || ended.si_pid)
			break;
		usleep(2000);
	}
	end_probe(p, 0);
}
static void stop_probes(void) {
	for (int i = 0; i < PROBES; i++)
		if (probes[i].pid)
			kill(-probes[i].pid, SIGKILL);
}
static void obey(const char* line) {
	int a, b;
	char name[33];
	unsigned long long start;
	if (sscanf(line, "signal %d %llu %d", &a, &start, &b) == 3)
		send_signal(a, start, b);
	else if (sscanf(line, "probe %32s", name) == 1)
		start_probe(name);
	else if (sscanf(line, "every %d", &a) == 1 && a >= 1 && a <= 60)
		every = a;
	else if (sscanf(line, "level %d", &a) == 1 && a >= 1 && a <= 2)
		level = a;
	else if (sscanf(line, "pause %d", &a) == 1)
		paused = a;
}
static void reading(void) {
	pulse_tick(level);
	send_names();
	send_sample();
}
int main(int argc, char** argv) {
	read_only = argc == 2 && !strcmp(argv[1], "--read-only");
	if (argc > 1 + read_only || isatty(1)) {
		fprintf(stderr, "%s [--read-only] sends readings to a Cachy Pulse window. It is started over SSH.\n", argv[0]);
		return 2;
	}
	static char buffer[1 << 18];
	setvbuf(stdout, buffer, _IOFBF, sizeof buffer);
	pulse_init();
	WireHello hello = {WIRE_VERSION, sizeof(Pulse), sizeof(PulseProc), sizeof(PulseGroup), (int32_t)getuid(), (int32_t)sysconf(_SC_CLK_TCK)};
	head(WIRE_HELLO, sizeof hello);
	put(&hello, sizeof hello);
	send_probes();
	pulse_processes(1);
	usleep(250000); // The first rates need a short interval behind them.
	reading();
	double last = pulse_now();
	char line[256];
	size_t used = 0;
	for (;;) {
		if (fflush(stdout))
			return 1;
		double wait = last + every - pulse_now();
		struct pollfd in[1 + PROBES] = {{0, POLLIN, 0}};
		if (paused)
			wait = 3600;
		for (int i = 0; i < PROBES; i++) {
			in[1 + i] = (struct pollfd){probes[i].pid ? probes[i].fd : -1, POLLIN, 0};
			if (probes[i].pid && probes[i].until - pulse_now() < wait)
				wait = probes[i].until - pulse_now();
		}
		int n = poll(in, 1 + PROBES, wait <= 0 ? 0 : (int)(wait * 1000) + 1);
		if (n < 0 && errno != EINTR)
			return 1;
		for (int i = 0; i < PROBES; i++) {
			if (n > 0 && in[1 + i].revents)
				read_probe(&probes[i]);
			else if (probes[i].pid && pulse_now() >= probes[i].until)
				end_probe(&probes[i], WIRE_PROBE_LATE);
		}
		if (n > 0 && in[0].revents) {
			ssize_t got = read(0, line + used, sizeof line - 1 - used);
			if (got <= 0) {
				stop_probes();
				return 0;
			}
			used += got;
			line[used] = 0;
			char *at = line, *end;
			for (; (end = strchr(at, '\n')); at = end + 1) {
				*end = 0;
				obey(at);
			}
			used = strlen(at);
			memmove(line, at, used);
			if (used == sizeof line - 1)
				used = 0;
		}
		if (!paused && pulse_now() >= last + every) {
			// Keep an even beat, but start afresh after a pause or a stalled connection.
			last = pulse_now() - last > every + 1 ? pulse_now() : last + every;
			reading();
		}
	}
}
