#define _GNU_SOURCE
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "sampler.h"

// Pressure stall accounting per control group. Every systemd service, application and slice has its
// own stall counters, so the waiting behind the system-wide figure can be traced to its owner.
#define ROOT "/sys/fs/cgroup"
typedef unsigned long long U;
typedef struct {
	U stall[3], usage, periods, throttled, high;
	int rated; // Has at least one measured interval behind its averages.
} Counters;
static Counters* before; // Parallel to pulse_data.groups.
static double last;

static int slurp(int dir, const char* name, char* b, size_t n) {
	int fd = openat(dir, name, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return 0;
	ssize_t z = read(fd, b, n - 1);
	close(fd);
	b[z > 0 ? z : 0] = 0;
	return z > 0;
}
static U field(const char* text, const char* key) {
	size_t n = strlen(key);
	for (const char* p = text; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : p)
		if (!strncmp(p, key, n) && p[n] == ' ')
			return strtoull(p + n + 1, NULL, 10);
	return 0;
}
static void strip(char* s, const char* suffix) {
	size_t n = strlen(s), k = strlen(suffix);
	if (n > k && !strcmp(s + n - k, suffix))
		s[n - k] = 0;
}
// Turn a unit name into something recognisable: app-org.kde.konsole-24073.scope becomes konsole.
static void friendly(const char* path, char* out, size_t size) {
	const char* base = strrchr(path, '/');
	base = base ? base + 1 : path;
	char s[200], *w = s;
	for (const char* r = base; *r && w < s + sizeof s - 1;) {
		unsigned c;
		if (r[0] == '\\' && r[1] == 'x' && sscanf(r + 2, "%2x", &c) == 1) {
			*w++ = (char)c;
			r += 4;
		} else
			*w++ = *r++;
	}
	*w = 0;
	if (!strncmp(s, "tab(", 4)) {
		snprintf(out, size, "terminal tab %d", atoi(s + 4));
		return;
	}
	if (!strncmp(s, "docker-", 7)) {
		snprintf(out, size, "container %.12s", s + 7);
		return;
	}
	if (!strncmp(s, "run-", 4)) {
		snprintf(out, size, "one-off job");
		return;
	}
	strip(s, ".service");
	strip(s, ".scope");
	strip(s, ".slice");
	char* name = s;
	if (!strncmp(name, "app-", 4)) {
		name += 4;
		char* at = strchr(name, '@');
		if (at)
			*at = 0;
		char* dash = strrchr(name, '-');
		if (dash && dash[1] && strspn(dash + 1, "0123456789") == strlen(dash + 1))
			*dash = 0;
		char* dot = strrchr(name, '.');
		if (dot && dot[1])
			name = dot + 1;
	}
	snprintf(out, size, "%.55s", name);
}
static int same_or_below(const char* path, const char* parent) {
	size_t n = strlen(parent);
	return !strncmp(path, parent, n) && (!path[n] || path[n] == '/');
}

static PulseGroup* next;
static Counters* counters;
static int count;
static double dt, blend;

static double percent(U now, U then, double scale) {
	return now >= then && dt > 0 ? fmin(100, (now - then) / scale / dt * 100) : 0;
}
static void smooth(double* value, double sample, int fresh) {
	*value = fresh ? sample : *value + (sample - *value) * blend;
}
static void visit(int parent, const char* name, const char* path) {
	int fd = openat(parent, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0)
		return;
	int slot = -1;
	if (*path && count < PULSE_GROUPS && strlen(path) < sizeof next[0].path) {
		char b[4096];
		static const char* files[] = {"cpu.pressure", "memory.pressure", "io.pressure"};
		PulseGroup g = {.quota = -1, .memory = -1, .memory_limit = -1};
		Counters c = {0};
		strcpy(g.path, path);
		int known = -1;
		for (int i = 0; i < pulse_data.ngroup && known < 0; i++)
			if (!strcmp(pulse_data.groups[i].path, path))
				known = i;
		if (known >= 0)
			g = pulse_data.groups[known];
		else
			friendly(path, g.name, sizeof g.name);
		for (int k = 0; k < 3; k++)
			if (slurp(fd, files[k], b, sizeof b)) {
				const char* total = strstr(b, "total=");
				c.stall[k] = total ? strtoull(total + 6, NULL, 10) : 0;
				g.total[k] = c.stall[k] / 1e6;
			}
		if (slurp(fd, "cpu.stat", b, sizeof b)) {
			c.usage = field(b, "usage_usec");
			c.periods = field(b, "nr_periods");
			c.throttled = field(b, "nr_throttled");
		}
		g.quota = g.memory = g.memory_limit = -1;
		double quota, period;
		if (slurp(fd, "cpu.max", b, sizeof b) && sscanf(b, "%lf %lf", &quota, &period) == 2 && period > 0)
			g.quota = quota / period;
		if (slurp(fd, "memory.current", b, sizeof b))
			g.memory = strtod(b, NULL) / 1073741824;
		static const char* limits[] = {"memory.high", "memory.max"};
		for (int k = 0; k < 2; k++)
			if (slurp(fd, limits[k], b, sizeof b) && b[0] != 'm') {
				double v = strtod(b, NULL) / 1073741824;
				if (g.memory_limit < 0 || v < g.memory_limit)
					g.memory_limit = v;
			}
		if (g.memory_limit >= 0 && slurp(fd, "memory.events", b, sizeof b))
			c.high = field(b, "high") + field(b, "max");
		// A counter that went backwards belongs to a new unit that reuses the name.
		int usable = known >= 0 && c.usage >= before[known].usage;
		Counters old = usable ? before[known] : c;
		int fresh = !usable || !old.rated; // Start the average at the first real measurement.
		c.rated = usable;
		for (int k = 0; k < 3; k++)
			smooth(&g.stall[k], percent(c.stall[k], old.stall[k], 1e6), fresh);
		smooth(&g.cpu, usable && dt > 0 ? (c.usage - old.usage) / 1e4 / dt : 0, fresh);
		smooth(&g.throttled,
		       c.periods > old.periods ? 100. * (c.throttled - old.throttled) / (c.periods - old.periods) : 0, fresh);
		smooth(&g.reclaim, c.high > old.high ? 100 : 0, fresh);
		g.leaf = 1;
		slot = count++;
		next[slot] = g;
		counters[slot] = c;
	}
	DIR* d = fdopendir(fd);
	if (!d) {
		close(fd);
		return;
	}
	struct dirent* e;
	while ((e = readdir(d))) {
		if (e->d_type != DT_DIR || e->d_name[0] == '.')
			continue;
		char child[512];
		if (snprintf(child, sizeof child, "%s%s%s", path, *path ? "/" : "", e->d_name) >= (int)sizeof child)
			continue;
		if (slot >= 0)
			next[slot].leaf = 0;
		visit(dirfd(d), e->d_name, child);
	}
	closedir(d);
}
void pulse_groups(void) {
	double now = pulse_now();
	dt = last ? now - last : 0;
	blend = 1 - exp(-dt / 10); // Ten second average, like the figure the kernel reports.
	next = calloc(PULSE_GROUPS, sizeof *next);
	counters = calloc(PULSE_GROUPS, sizeof *counters);
	if (!next || !counters) {
		free(next);
		free(counters);
		return;
	}
	count = 0;
	visit(AT_FDCWD, ROOT, "");
	free(pulse_data.groups);
	free(before);
	pulse_data.groups = next;
	pulse_data.ngroup = count;
	before = counters;
	last = now;
}
int pulse_group_of(int pid) {
	char path[48], b[1024];
	snprintf(path, sizeof path, "/proc/%d/cgroup", pid);
	if (!slurp(AT_FDCWD, path, b, sizeof b))
		return -1;
	char* p = strstr(b, "0::/");
	if (!p)
		return -1;
	p += 4;
	p[strcspn(p, "\n")] = 0;
	for (int i = 0; i < pulse_data.ngroup; i++)
		if (!strcmp(pulse_data.groups[i].path, p))
			return i;
	return -1;
}
// The programs using most CPU inside a group, or anywhere when group is negative.
void pulse_busiest(const Pulse* s, int group, char* out, size_t size) {
	struct {
		const char* name;
		double pct;
		int n;
	} top[64];
	int n = 0;
	out[0] = 0;
	for (int i = 0; i < s->np; i++) {
		const PulseProc* p = &s->procs[i];
		if (p->pct < 1 || (group >= 0 && (p->group < 0 || p->group >= s->ngroup ||
		                                  !same_or_below(s->groups[p->group].path, s->groups[group].path))))
			continue;
		int k = 0;
		while (k < n && strcmp(top[k].name, p->name))
			k++;
		if (k == 64)
			continue;
		if (k == n) {
			top[n].name = p->name;
			top[n].pct = top[n].n = 0;
			n++;
		}
		top[k].pct += p->pct;
		top[k].n++;
	}
	size_t used = 0;
	for (int shown = 0; shown < 3; shown++) {
		int best = -1;
		for (int k = 0; k < n; k++)
			if (top[k].pct > 0 && (best < 0 || top[k].pct > top[best].pct))
				best = k;
		if (best < 0 || used + 60 > size)
			break;
		used += snprintf(out + used, size - used, "%s%s", shown ? ", " : "", top[best].name);
		if (top[best].n > 1)
			used += snprintf(out + used, size - used, " ×%d", top[best].n);
		used += snprintf(out + used, size - used, " (%.1f CPUs)", top[best].pct / 100);
		top[best].pct = 0;
	}
}
int pulse_blame(const Pulse* s, int kind) {
	int best = -1;
	for (int i = 0; i < s->ngroup; i++) {
		const PulseGroup* g = &s->groups[i];
		// A limit is the more useful answer than one of the jobs squeezed underneath it.
		int limited = (kind == 0 && g->throttled > 5) || (kind == 1 && g->reclaim > 5);
		if (!g->leaf && !limited)
			continue;
		double score = g->stall[kind] * (limited ? 1.5 : 1);
		const PulseGroup* b = best < 0 ? NULL : &s->groups[best];
		int blimited = b && ((kind == 0 && b->throttled > 5) || (kind == 1 && b->reclaim > 5));
		if (g->stall[kind] >= 1 && (!b || score > b->stall[kind] * (blimited ? 1.5 : 1)))
			best = i;
	}
	return best;
}
void pulse_cause(const Pulse* s, int kind, char* out, size_t size) {
	int i = pulse_blame(s, kind);
	char who[256];
	out[0] = 0;
	if (i < 0)
		return;
	const PulseGroup* g = &s->groups[i];
	pulse_busiest(s, i, who, sizeof who);
	const char *open = *who ? " Running: " : "", *end = *who ? "." : "";
	if (kind == 0 && g->throttled > 5)
		snprintf(out, size, "%s is held back by its own limit of %g CPUs (paused in %.0f %% of periods).%s%s%s%s", g->name,
		         g->quota, g->throttled, s->busy[0] < 85 ? " Other programs are not short of CPU." : "", open, who, end);
	else if (kind == 0 && s->busy[0] >= 85) {
		pulse_busiest(s, -1, who, sizeof who);
		snprintf(out, size, "All CPUs are busy. Largest users: %s. Waiting longest: %s.", who, g->name);
	} else if (kind == 0)
		snprintf(out, size, "%s is waiting for CPU although the machine is only %.0f %% busy, typically more threads than the CPUs it may use.%s%s%s",
		         g->name, s->busy[0], open, who, end);
	else if (kind == 1 && g->reclaim > 5)
		snprintf(out, size, "%s is at its own memory limit of %.1f GiB (using %.1f).%s%s%s", g->name, g->memory_limit,
		         g->memory, open, who, end);
	else
		snprintf(out, size, "%s is waiting longest for %s.%s%s%s", g->name, kind == 1 ? "memory" : "disk", open, who, end);
}
