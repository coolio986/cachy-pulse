#pragma once
// One monitored PC and an hour of samples for every plotted value.
#include "sampler.h"
#include <QDateTime>
#include <pwd.h>
#include <cerrno>
#include <csignal>
#include <unistd.h>
#include <QHash>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <deque>
#include <functional>
#include <memory>
#include <vector>

// Fixed-capacity series. Index 0 is the oldest retained sample.
class Ring {
	std::vector<double> data;
	int head = 0;

public:
	static constexpr int Capacity = 3600;
	int size() const {
		return int(data.size());
	}
	void push(double v) {
		if (size() < Capacity)
			data.push_back(v);
		else {
			data[head] = v;
			head = (head + 1) % Capacity;
		}
	}
	double at(int i) const {
		return data[(head + i) % data.size()];
	}
	double last() const {
		return data.empty() ? std::numeric_limits<double>::quiet_NaN() : at(size() - 1);
	}
	void clear() {
		data.clear();
		head = 0;
	}
};

// One process, kept for as long as any retained sample mentions it.
struct Program {
	int pid;
	unsigned long long start;
	QString name, command;
	double seen; // Time of the latest sample in which it existed
};
// What was running at one sample.
struct Moment {
	struct CpuUse {
		std::shared_ptr<const Program> program;
		float pct, mib;
	};
	struct GpuUse {
		std::shared_ptr<const Program> program;
		int gpu;
		float busy, mib;
	};
	std::vector<CpuUse> cpu;
	std::vector<GpuUse> gpu;
	std::array<QString, 3> stalled; // Service or application waiting longest for CPU, memory, I/O
};

struct Store {
	const Pulse* data = nullptr; // Readings that record() copies
	std::function<QString(int, unsigned long long)> command;
	// Called when a period was selected on a graph, with the series it belongs to and optionally a process.
	std::function<void(const Ring*, int)> inspect;
	std::deque<Moment> moments; // Parallel to t.
	QHash<int, std::shared_ptr<Program>> programs;
	double from = 0, to = 0; // Selected period in wall clock seconds
	struct Gpu {
		Ring busy, vram, power, temp, fan;
	};
	Ring t; // Wall clock seconds for every sample below.
	Ring cpuTemp, ccd1, ccd2, cpu, user, system, iowait, ghz, ghzMax, load, memory, swap, rx, tx, rd, wr, dimm, watts;
	std::array<Ring, 3> pressure;
	std::vector<Ring> core, sensor;
	std::vector<Gpu> gpu;
	std::vector<std::array<Ring, 2>> disk, net;
	int window = 60; // Seconds shown by every plot.

	// Plots keep pointers to these series, so the lists must never reallocate.
	Store() {
		core.reserve(PULSE_CPUS);
		sensor.reserve(PULSE_SENSORS);
		gpu.reserve(PULSE_GPUS);
		disk.reserve(PULSE_DISKS);
		net.reserve(PULSE_NETS);
	}

	bool selected() const {
		return to > 0;
	}
	const Moment& moment(int i) const {
		return moments[i];
	}
	// Seconds covered by a sample. A pause does not count.
	double length(int i) const {
		double d = i > 0 ? t.at(i) - t.at(i - 1) : t.size() > 1 ? t.at(1) - t.at(0) : 1;
		return d > 25 || d <= 0 ? 1 : d;
	}
	std::shared_ptr<Program> program(int pid, unsigned long long start, const char* name) {
		auto& p = programs[pid];
		// A process that renamed itself has usually started another program.
		if (!p || p->start != start || p->name != QString::fromUtf8(name))
			p = std::make_shared<Program>(Program{pid, start, QString::fromUtf8(name), command ? command(pid, start).left(600) : QString(), 0});
		return p;
	}
	// Idle programs without much memory are left out to keep an hour small.
	void remember() {
		const Pulse& s = *data;
		const double now = t.last();
		Moment m;
		QHash<int, bool> alive;
		alive.reserve(s.np);
		for (int i = 0; i < s.np; i++) {
			const PulseProc& p = s.procs[i];
			alive[p.pid] = true;
			bool gpu = false;
			for (int k = 0; k < s.ngpuproc; k++)
				gpu |= s.gpuprocs[k].pid == p.pid;
			auto known = programs.find(p.pid);
			if (known != programs.end() && (*known)->start == p.start)
				(*known)->seen = now;
			if (p.pct < 0.3 && p.mib < 150 && !gpu)
				continue;
			auto program = this->program(p.pid, p.start, p.name);
			program->seen = now;
			m.cpu.push_back({program, float(p.pct), float(p.mib)});
			for (int k = 0; k < s.ngpuproc; k++)
				if (s.gpuprocs[k].pid == p.pid)
					m.gpu.push_back({program, s.gpuprocs[k].gpu, float(std::max(0., s.gpuprocs[k].now)), float(std::max(0., s.gpuprocs[k].mib))});
		}
		for (int k = 0; k < 3; k++)
			if (int g = pulse_blame(&s, k); g >= 0)
				m.stalled[k] = QString::fromUtf8(s.groups[g].name);
		m.cpu.shrink_to_fit();
		m.gpu.shrink_to_fit();
		moments.push_back(std::move(m));
		while (int(moments.size()) > t.size())
			moments.pop_front();
		for (auto it = programs.begin(); it != programs.end();)
			it = alive.contains(it.key()) ? std::next(it) : programs.erase(it);
	}
	// Unavailable readings are negative in the sampler and gaps in a plot.
	static double value(double v) {
		return v < 0 ? std::numeric_limits<double>::quiet_NaN() : v;
	}
	// Series that appear after start are padded so every ring shares the time index.
	void put(Ring& r, double v) {
		while (r.size() < t.size() - 1)
			r.push(std::numeric_limits<double>::quiet_NaN());
		r.push(v);
	}
	void record() {
		const Pulse& s = *data;
		t.push(QDateTime::currentMSecsSinceEpoch() / 1000.);
		put(cpuTemp, value(s.temps[0]));
		put(ccd1, value(s.temps[1]));
		put(ccd2, value(s.temps[2]));
		put(cpu, s.busy[0]);
		put(user, s.split[0]);
		put(system, s.split[1]);
		put(iowait, s.split[2]);
		put(ghz, s.ghz);
		put(ghzMax, s.ghz_max);
		put(load, s.load1);
		put(memory, s.used);
		put(swap, s.swused);
		put(rx, s.rates[0]);
		put(tx, s.rates[1]);
		put(rd, s.rates[2]);
		put(wr, s.rates[3]);
		put(dimm, value(s.dimm));
		put(watts, value(s.cpu_watts));
		for (int i = 0; i < 3; i++)
			put(pressure[i], value(s.pressure[i]));
		core.resize(std::max<size_t>(core.size(), s.threads));
		for (int i = 0; i < s.threads; i++)
			put(core[i], s.busy[i + 1]);
		sensor.resize(std::max<size_t>(sensor.size(), s.nsensor));
		for (int i = 0; i < s.nsensor; i++)
			put(sensor[i], value(s.sensors[i].value));
		gpu.resize(std::max<size_t>(gpu.size(), s.ngpu));
		for (int i = 0; i < s.ngpu; i++) {
			const PulseGpu& g = s.gpus[i];
			put(gpu[i].busy, value(g.busy));
			put(gpu[i].vram, value(g.mem_used));
			put(gpu[i].power, value(g.power));
			put(gpu[i].temp, value(g.temp));
			put(gpu[i].fan, value(g.fan));
		}
		disk.resize(std::max<size_t>(disk.size(), s.ndisk));
		for (int i = 0; i < s.ndisk; i++) {
			put(disk[i][0], s.disks[i].rd);
			put(disk[i][1], s.disks[i].wr);
		}
		net.resize(std::max<size_t>(net.size(), s.nnet));
		for (int i = 0; i < s.nnet; i++) {
			put(net[i][0], s.nets[i].rx);
			put(net[i][1], s.nets[i].tx);
		}
		remember();
	}
};

// A PC being watched. This one is read directly, others through their agent (remote.h).
struct Machine {
	const Pulse& data;
	Store store;
	QString id, name;        // The id is empty for this PC.
	int uid = int(getuid()); // User whose processes can be signalled
	double hz = double(sysconf(_SC_CLK_TCK));

	explicit Machine(const Pulse& data) : data(data) {
		reset();
	}
	Machine(const Machine&) = delete;
	virtual ~Machine() = default;
	// Forget the past. Only while no page exists, because pages point at the series.
	void reset() {
		int window = store.window;
		store = Store();
		store.window = window;
		store.data = &data;
		store.command = [this](int pid, unsigned long long start) { return command(pid, start); };
	}
	virtual bool local() const {
		return true;
	}
	virtual QString command(int pid, unsigned long long) const {
		char text[4096];
		return pulse_cmdline(pid, text, sizeof text) ? QString::fromUtf8(text) : QString();
	}
	virtual QString user(int uid) const {
		const passwd* entry = getpwuid(uid);
		return entry ? QString::fromUtf8(entry->pw_name) : QString::number(uid);
	}
	// Reports 0, an errno, -1 when the process has gone, or -2 when the PC cannot be reached.
	virtual void signal(int pid, unsigned long long start, int sig, std::function<void(int)> done) {
		// A PID can be reused. Signal only the process that was selected.
		done(pulse_proc_start(pid) != start ? -1 : ::kill(pid, sig) ? errno : 0);
	}
};
