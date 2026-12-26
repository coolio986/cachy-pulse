// Sends this machine's readings to a Cachy Pulse window on another one. Started over SSH, see wire.h.
#define _GNU_SOURCE
#include <errno.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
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
static void obey(const char* line) {
	int a, b;
	unsigned long long start;
	if (sscanf(line, "signal %d %llu %d", &a, &start, &b) == 3)
		send_signal(a, start, b);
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
		struct pollfd in = {0, POLLIN, 0};
		int n = poll(&in, 1, paused ? -1 : wait <= 0 ? 0 : (int)(wait * 1000) + 1);
		if (n < 0 && errno != EINTR)
			return 1;
		if (n > 0) {
			ssize_t got = read(0, line + used, sizeof line - 1 - used);
			if (got <= 0)
				return 0;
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
			continue;
		}
		if (!paused && pulse_now() >= last + every) {
			// Keep an even beat, but start afresh after a pause or a stalled connection.
			last = pulse_now() - last > every + 1 ? pulse_now() : last + every;
			reading();
		}
	}
}
