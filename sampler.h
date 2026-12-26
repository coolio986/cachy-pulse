#ifndef CACHY_PULSE_SAMPLER_H
#define CACHY_PULSE_SAMPLER_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

enum {
	PULSE_CPUS = 1024,
	PULSE_HISTORY = 160,
	PULSE_GPUS = 4,
	PULSE_SENSORS = 128,
	PULSE_DISKS = 16,
	PULSE_NETS = 16,
	PULSE_MOUNTS = 32,
	PULSE_GPU_PROCS = 128,
	PULSE_GROUPS = 512
};

typedef struct {
	int pid;
	char name[32];
	double pct, mib;          // CPU percent of one logical CPU, resident MiB
	int ppid, uid, threads, nice;
	char state;               // R, S, D, Z, T, I ...
	char kernel;              // Kernel thread
	unsigned long long start; // Start time in clock ticks, identifies a PID across reuse
	double seconds;           // Total CPU time
	double rd, wr;            // Disk bytes/s. Negative indicates unavailable.
	double gpu_mib;           // Video memory. Negative indicates none reported.
	int group;                // Index into pulse_data.groups, or -1
	double wait;              // Percent of one CPU spent runnable but not running. Negative when not sampled.
} PulseProc;

typedef struct {
	char name[64];
	double temp, busy;          // Celsius and percent. Negative indicates unavailable.
	double hist[PULSE_HISTORY]; // GPU utilization, newest sample at right.
	double mem_used, mem_total; // MiB
	double power, power_limit;  // W
	double fan;                 // Percent
	double clock;               // Core clock in MHz
} PulseGpu;

typedef struct {
	char chip[56], label[40];
	char kind;                // t °C, f RPM, v V, p W, c A, q MHz, % percent
	char dimm;                // Memory module temperature
	double value, low, high;  // Now, session minimum and maximum. Negative indicates unavailable.
	double warn, crit;        // Driver limits. Negative indicates unavailable.
} PulseSensor;

typedef struct {
	char name[24], model[48];
	double rd, wr, busy, size; // bytes/s, bytes/s, percent of time busy, GiB
} PulseDisk;

typedef struct {
	char name[24], addr[48];
	int up, speed;                 // Link state, Mb/s or negative
	double rx, tx;                 // bytes/s
	double rx_total, tx_total;     // bytes since boot
} PulseNet;

typedef struct {
	char dev[48], path[80], fs[12];
	double total, free; // GiB
} PulseMount;

typedef struct {
	int pid, gpu;
	double mib;  // Negative indicates unavailable.
	double busy; // Percent of the adapter, five second average. Negative indicates unavailable.
	double now;  // The latest reading behind that average
} PulseGpuProc;

typedef struct {
	char path[300], name[56];
	int leaf;             // No groups below this one
	double stall[3];      // CPU, memory, I/O: percent of time with work stalled, ten second average
	double total[3];      // Seconds stalled since the group was created
	double cpu;           // Percent of one CPU
	double quota;         // CPU limit in CPUs. Negative indicates none.
	double throttled;     // Percent of scheduling periods cut short by the limit
	double memory, memory_limit; // GiB. Negative indicates unavailable or none.
	double reclaim;       // Percent of recent time spent pushed back at the memory limit
} PulseGroup;

typedef struct {
	char model[100], load[80], kernel[128], hostname[128];
	int ngpu;
	PulseGpu gpus[PULSE_GPUS];
	int threads, np;
	// Overall utilization first, followed by the logical CPUs.
	double busy[PULSE_CPUS + 1];
	// CPU package, CCD1, CCD2 in Celsius. Negative indicates unavailable.
	double temps[3], peak;
	double ram, used, swap, swused; // GiB
	double pressure[3];             // CPU, memory, I/O PSI some avg10
	double rates[4];                // RX, TX, disk read, disk write in bytes/s
	double ghz, up, rootfree;       // Average GHz, seconds, GiB
	// Temperature, utilization, network and disk totals. Newest at right.
	double hist[4][PULSE_HISTORY];
	PulseProc* procs; // Owned by sampler, sortable until next scan.

	double mhz[PULSE_CPUS + 1];    // Per logical CPU, index 1 is the first CPU.
	double ghz_max;                // Fastest logical CPU
	double split[4];               // User, system, I/O wait, steal as percent of all CPU time
	double load1;
	int running, tasks;            // Runnable and total scheduler entities
	double memfree, cache, shmem, dirty; // GiB
	double zram_data, zram_used;   // Uncompressed data held and RAM it occupies, GiB
	double pressure_long[3][2];    // PSI some avg60 and avg300. Negative indicates unavailable.
	double pressure_full[3];       // PSI full avg10. Negative indicates unavailable.
	double dimm;                   // Hottest memory module in Celsius. Negative indicates unavailable.
	double cpu_watts;              // Processor package power. Negative indicates unavailable.
	char boot_id[40];
	int ngroup;
	PulseGroup* groups; // Replaced on every sample.
	int nsensor;
	PulseSensor sensors[PULSE_SENSORS];
	int ndisk;
	PulseDisk disks[PULSE_DISKS];
	int nnet;
	PulseNet nets[PULSE_NETS];
	int nmount;
	PulseMount mounts[PULSE_MOUNTS];
	int ngpuproc;
	PulseGpuProc gpuprocs[PULSE_GPU_PROCS];
} Pulse;

extern Pulse pulse_data;
void pulse_init(void);
// Process detail: 0 none, 1 CPU and memory, 2 adds per-process disk rates.
void pulse_tick(int processes);
void pulse_processes(int level);
double pulse_now(void);
void pulse_groups(void);
int pulse_group_of(int pid);
// Pressure kinds: 0 CPU, 1 memory, 2 I/O. The group most responsible, or -1.
int pulse_blame(const Pulse* s, int kind);
// One or two sentences on what lies behind the present pressure. Empty when nothing stands out.
void pulse_cause(const Pulse* s, int kind, char* out, size_t size);
void pulse_busiest(const Pulse* s, int group, char* out, size_t size);
// Command line with arguments separated by spaces. Returns 0 when unavailable.
int pulse_cmdline(int pid, char* out, size_t size);
// Start time in clock ticks, 0 when the process has gone.
unsigned long long pulse_proc_start(int pid);

// Crash-safe CSV recorder. Each sample reaches the disk before the call returns.
// dir may be NULL for the default state directory.
int pulse_rec_start(const char* dir);
int pulse_rec_write(void);
void pulse_rec_stop(const char* reason);
const char* pulse_rec_path(void);
const char* pulse_rec_dir(void);

#ifdef __cplusplus
}
#endif
#endif
