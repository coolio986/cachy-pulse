#define _GNU_SOURCE
#include <ctype.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "sampler.h"
#define W PULSE_HISTORY
#define H 90
#define CY "\033[1;96m"
#define GR "\033[1;92m"
#define AM "\033[1;93m"
#define RD "\033[1;91m"
#define VI "\033[1;95m"
#define FG "\033[0;37m"
#define WH "\033[1;97m"
#define BG "\033[48;5;234m"
#define BASE FG BG
static int cols, rows, y, page, interval = 1, paused, plain, byram;
static char lines[H][4096], previous[H][4096];
static int order(const void* a, const void* b) {
	const PulseProc *x = a, *z = b;
	if (!byram && x->pct != z->pct)
		return x->pct > z->pct ? -1 : 1;
	return (x->mib < z->mib) - (x->mib > z->mib);
}
static void line(const char* fmt, ...) {
	if (y >= rows)
		return;
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(lines[y++], sizeof lines[0], fmt, ap);
	va_end(ap);
}
static const char* heat(double v) {
	return v >= 90 ? RD : v >= 80 ? AM : GR;
}
static const char* blocks[] = {" ", "▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
static void chart(int h) {
	int w = (cols - 13) / 2;
	for (int j = h - 1; j >= 0; j--) {
		char graph[2][2048] = {{0}};
		for (int m = 0; m < 2; m++)
			for (int x = W - w; x < W; x++) {
				double v = pulse_data.hist[m][x];
				int q = (int)(v * h * .08 + .5) - 8 * j;
				if (j == 0 && v > 0 && q == 0)
					q = 1;
				if (q > 8)
					q = 8;
				if (q < 0)
					q = 0;
				strcat(graph[m], q ? blocks[q] : (j == 0 ? "·" : " "));
			}
		line(" %3d "
		     "%s%s" BASE "   %3d " CY "%s",
		     (j + 1) * 100 / h, heat(pulse_data.temps[0]), graph[0], (j + 1) * 100 / h, graph[1]);
	}
}
static char* value(double x, char* buf, const char* unit) {
	if (x < 0)
		strcpy(buf, "n/a");
	else
		snprintf(buf, 32, "%.1f%s", x, unit);
	return buf;
}
static void bar(const char* label, double a, double b, const char* color) {
	char s[1024] = {0};
	int w = cols - 36;
	int n = b > 0 ? (int)(w * a / b + .5) : 0;
	for (int i = 0; i < w; i++)
		strcat(s, i < n ? "━" : "·");
	line(" " WH "%-5s %s%s" BASE " %6.2f / %6.2f GiB", label, color, s, a, b);
}
// Scale combined throughput to the highest visible sample in each row.
static char* activity(int k, char* out) {
	int width = cols - 48;
	double high = 1;
	for (int i = W - width; i < W; i++)
		if (pulse_data.hist[k][i] > high)
			high = pulse_data.hist[k][i];
	out[0] = 0;
	for (int i = W - width; i < W; i++) {
		double v = pulse_data.hist[k][i];
		strcat(out, v > 0 ? blocks[1 + (int)(7 * (v / high))] : "·");
	}
	return out;
}
static void overview(void) {
	char v[8][32], spark[512];
	int w = (cols - 13) / 2;
	line(" " WH "%.*s" BASE "   %d threads   %.2f GHz avg", cols - 32, pulse_data.model, pulse_data.threads,
	     pulse_data.ghz);
	line(" " CY "CPU TEMP" BASE "  %s%-10s" BASE " peak %-9s%*s" CY "CPU BUSY" WH "  %5.1f%%",
	     heat(pulse_data.temps[0]), value(pulse_data.temps[0], v[0], "°C"),
	     value(pulse_data.peak, v[1], "°C"), w > 24 ? w - 24 : 1, "", pulse_data.busy[0]);
	int h = rows >= 34 ? 10 : rows >= 28 ? 6 : rows >= 23 ? 4 : 2;
	chart(h);
	line(" " BASE "CCD1 " WH "%s" BASE "   CCD2 " WH "%s" BASE "    Load 1/5/15m  " WH "%s",
	     value(pulse_data.temps[1], v[2], "°C"), value(pulse_data.temps[2], v[3], "°C"), pulse_data.load);
	int per = cols >= 80 ? 8 : 6;
	int gpus = pulse_data.ngpu;
	int room = rows - y - 9 - gpus;
	int max = room > 0 ? room * per : 0;
	if (max > pulse_data.threads)
		max = pulse_data.threads;
	if (max) {
		line(" " CY "LOGICAL CPUs" BASE "   utilization %%    %d of %d", max, pulse_data.threads);
		for (int i = 0; i < max; i += per) {
			char s[2048] = {0};
			for (int j = i; j < i + per && j < max; j++) {
				char tmp[128];
				double b = pulse_data.busy[j + 1];
				snprintf(tmp, sizeof tmp, BASE " %2d %s%s %3.0f ", j, b > 90 ? AM : CY,
				         blocks[b > 0 && b < 6.25 ? 1 : (int)(b * .08 + .5)], b);
				strcat(s, tmp);
			}
			line("%s", s);
		}
	}
	line(" " VI "MEMORY" BASE "   available " WH "%.2f GiB" BASE "     / free " WH "%.1f GiB",
	     pulse_data.ram - pulse_data.used, pulse_data.rootfree);
	bar("RAM", pulse_data.used, pulse_data.ram, VI);
	bar("SWAP", pulse_data.swused, pulse_data.swap, AM);
	line(" " CY "NETWORK" BASE "   ↓ " WH "%9.1f" BASE "   ↑ " WH "%9.1f" BASE " KiB/s  " CY "%s",
	     pulse_data.rates[0] / 1024, pulse_data.rates[1] / 1024, activity(2, spark));
	line(" " CY "DISK   " BASE "   R " WH "%9.1f" BASE "   W " WH "%9.1f" BASE " MiB/s  " VI "%s",
	     pulse_data.rates[2] / 1048576, pulse_data.rates[3] / 1048576, activity(3, spark));
	line(" " AM "STALLS" BASE "   10s   CPU %s   RAM %s   I/O %s", value(pulse_data.pressure[0], v[4], "%"),
	     value(pulse_data.pressure[1], v[5], "%"), value(pulse_data.pressure[2], v[6], "%"));
	for (int k = 0; k < 3; k++)
		if (pulse_data.pressure[k] >= 10 && y < rows - 2 - gpus) {
			char why[900];
			pulse_cause(&pulse_data, k, why, sizeof why);
			int room = cols - 11;
			for (char* p = why; *p && y < rows - 2 - gpus;) { // Wrap at spaces.
				int n = (int)strlen(p);
				if (n > room)
					for (n = room; n > room / 2 && p[n] != ' ';)
						n--;
				line(" " AM "%s" BASE "    %.*s", p == why ? "  why" : "     ", n, p);
				p += n;
				while (*p == ' ')
					p++;
			}
			break;
		}
	for (int i = 0; i < gpus; i++) {
		const PulseGpu* g = &pulse_data.gpus[i];
		char extra[64] = "";
		int used = 0;
		if (g->mem_total > 0)
			used += snprintf(extra, sizeof extra, " %4.1f/%.*fG", g->mem_used / 1024, g->mem_total < 10240 ? 1 : 0,
			                 g->mem_total / 1024);
		if (g->power >= 0)
			used += snprintf(extra + used, sizeof extra - used, " %3.0fW", g->power);
		int width = cols - 50 - used;
		spark[0] = 0;
		for (int j = 160 - (width > 0 ? width : 0); j < 160; j++) {
			double u = g->hist[j];
			strcat(spark, u <= 0 ? "·" : blocks[u >= 100 ? 8 : 1 + (int)(7 * u / 100)]);
		}
		line(" " VI "GPU " WH "%-17.17s %s%8s" BASE " load " CY "%7s" WH "%s  " CY "%s", g->name, heat(g->temp),
		     value(g->temp, v[0], "°C"), value(g->busy, v[1], "%"), extra, spark);
	}
	if (y < rows - 1)
		line(" " BASE "Kernel %.26s    Up %dd %02dh %02dm", pulse_data.kernel, (int)pulse_data.up / 86400,
		     (int)pulse_data.up / 3600 % 24, (int)pulse_data.up / 60 % 60);
}
static void processes(void) {
	if (pulse_data.np)
		qsort(pulse_data.procs, pulse_data.np, sizeof(PulseProc), order);
	line(" " CY "PROCESSES" BASE "   %d visible   sorted by %s   100%% = one thread", pulse_data.np,
	     byram ? "RSS" : "CPU");
	line(" " VI "%8s   %-26s %9s %11s", "PID", "COMMAND", "CPU %", "RSS MiB");
	for (int i = 0; i < pulse_data.np && y < rows - 1; i++) {
		PulseProc p = pulse_data.procs[i];
		line(" %8d   " WH "%-26.26s " CY "%9.1f " BASE "%11.1f", p.pid, p.name, p.pct, p.mib);
	}
}
static volatile sig_atomic_t stop, resize = 1, suspend;
static struct termios orig;
static void signal_handler(int sig) {
	if (sig == SIGWINCH)
		resize = 1;
	else if (sig == SIGTSTP)
		suspend = 1;
	else
		stop = 1;
}
static void leave(void) {
	printf("\033[0m\033[?25h\033[?1049l");
	fflush(stdout);
	tcsetattr(0, TCSANOW, &orig);
}
static void enter(void) {
	struct termios raw = orig;
	raw.c_lflag &= ~(ICANON | ECHO);
	raw.c_iflag &= ~IXON;
	tcsetattr(0, TCSANOW, &raw);
	printf("\033[?1049h\033[?25l");
	resize = 1;
}
static void draw(void) {
	if (resize) {
		resize = 0;
		struct winsize ws = {0};
		ioctl(1, TIOCGWINSZ, &ws);
		rows = ws.ws_row ? ws.ws_row : 24;
		cols = ws.ws_col ? ws.ws_col : 80;
		if (rows > H)
			rows = H;
		if (cols > W)
			cols = W;
		memset(previous, 0, sizeof previous);
		if (!plain)
			printf("\033[2J");
	}
	y = 0;
	time_t t = time(NULL);
	char clock[16];
	strftime(clock, sizeof clock, "%T", localtime(&t));
	line(" " CY "CACHY" WH " PULSE" BASE "   %-16.16s  %s%-6s" BASE "  %ds   %s", pulse_data.hostname,
	     paused ? AM : GR, paused ? "PAUSED" : "LIVE", interval, clock);
	if (cols < 64 || rows < 18)
		line(" Resize to 64 x 18 or larger.  q quit");
	else if (page)
		processes();
	else
		overview();
	while (y < rows - 1)
		line(" ");
	line(CY " p" BASE " %s  " CY "m" BASE " sort  " CY "space" BASE " pause  " CY "+/-" BASE " speed  " CY
	        "q" BASE " quit",
	     page ? "overview" : "processes");
	for (int i = 0; i < y; i++) {
		if (!plain && !strcmp(lines[i], previous[i]))
			continue;
		strcpy(previous[i], lines[i]);
		if (!plain)
			printf("\033[%d;1H" BASE "\033[K", i + 1);
		int x = 0;
		for (unsigned char* p = (unsigned char*)lines[i]; *p && x < cols; p++) {
			if (*p == 27) {
				while (*p && *p != 'm') {
					if (!plain)
						putchar(*p);
					p++;
				}
				if (!*p)
					break;
				if (!plain)
					putchar(*p);
			} else {
				putchar(*p);
				if ((*p & 192) != 128)
					x++;
				if (x == cols)
					while ((p[1] & 192) == 128)
						putchar(*++p);
			}
		}
		if (plain)
			putchar('\n');
	}
	fflush(stdout);
}
// Headless flight recorder. Writes one durable CSV line per interval until signalled.
static int record(const char* dir, int every) {
	int signals[] = {SIGINT, SIGTERM, SIGHUP, SIGQUIT};
	for (unsigned i = 0; i < sizeof signals / sizeof *signals; i++)
		signal(signals[i], signal_handler);
	pulse_init();
	usleep(250000);
	if (pulse_rec_start(dir)) {
		perror("cachy-pulse: cannot start recording");
		return 1;
	}
	printf("Recording to %s\n", pulse_rec_path());
	fflush(stdout);
	double next = pulse_now();
	int failed = 0;
	while (!stop && !failed) {
		pulse_tick(1);
		failed = pulse_rec_write() != 0;
		next += every;
		double wait = next - pulse_now();
		if (wait < 0) {
			next = pulse_now();
			continue;
		}
		struct timespec ts = {(time_t)wait, (long)((wait - (time_t)wait) * 1e9)};
		nanosleep(&ts, NULL);
	}
	if (failed)
		perror("cachy-pulse: recording stopped");
	pulse_rec_stop(failed ? "error" : "signal");
	return failed;
}
int main(int argc, char** argv) {
	if (argc > 1 && !strcmp(argv[1], "--record")) {
		const char* dir = NULL;
		int every = 1, ok = 1;
		for (int i = 2; i < argc; i += 2) {
			if (i + 1 < argc && !strcmp(argv[i], "--dir"))
				dir = argv[i + 1];
			else if (i + 1 < argc && !strcmp(argv[i], "--interval"))
				every = atoi(argv[i + 1]);
			else
				ok = 0;
		}
		if (ok && every >= 1 && every <= 3600)
			return record(dir, every);
		argc = 3;
	}
	plain = argc == 2 && !strcmp(argv[1], "--once");
	if ((argc > 1 && !plain) || (!plain && (!isatty(1) || tcgetattr(0, &orig)))) {
		fprintf(stderr, "Usage: cachy-pulse [--once | --record [--dir DIR] [--interval SECONDS]]\n");
		return 1;
	}
	pulse_init();
	usleep(250000);
	pulse_tick(0);
	if (plain) {
		draw();
		return 0;
	}
	int signals[] = {SIGWINCH, SIGINT, SIGTERM, SIGHUP, SIGQUIT, SIGTSTP};
	for (unsigned i = 0; i < sizeof signals / sizeof *signals; i++)
		signal(signals[i], signal_handler);
	atexit(leave);
	enter();
	double next = pulse_now() + interval;
	int dirty = 1;
	while (!stop) {
		if (suspend) {
			suspend = 0;
			leave();
			raise(SIGSTOP);
			enter();
		}
		if (!paused && pulse_now() >= next) {
			pulse_tick(page);
			next = pulse_now() + interval;
			dirty = 1;
		}
		if (dirty || resize) {
			draw();
			dirty = 0;
		}
		struct pollfd fd = {0, POLLIN, 0};
		double wait = next - pulse_now();
		if (poll(&fd, 1, paused ? 500 : wait <= 0 ? 0 : (int)(wait * 1000) + 1) <= 0)
			continue;
		char c;
		if (read(0, &c, 1) != 1)
			break;
		switch (tolower((unsigned char)c)) {
		case 'q':
			stop = 1;
			break;
		case 'p':
			page = !page;
			pulse_processes(page);
			break;
		case 'm':
			if (page)
				byram = !byram;
			break;
		case ' ':
			paused = !paused;
			next = pulse_now();
			break;
		case '+':
		case '=':
			if (interval > 1)
				interval--;
			next = pulse_now() + interval;
			break;
		case '-':
			if (interval < 10)
				interval++;
			next = pulse_now() + interval;
			break;
		default:
			continue;
		}
		dirty = 1;
	}
	return 0;
}
