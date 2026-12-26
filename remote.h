#pragma once
// Another PC, read through cachy-pulse-agent over SSH. See wire.h for the conversation.
#include "history.h"
#include "wire.h"
#include <QtCore>
#include <cstring>

struct Address {
	QString name, host, user, key;

	QString title() const {
		return name.isEmpty() ? host : name;
	}
	// The host and user become arguments of ssh, so nothing that could read as an option gets through.
	bool valid() const {
		static const QRegularExpression safe("^[A-Za-z0-9_][A-Za-z0-9_.:%-]*$");
		return safe.match(host).hasMatch() && (user.isEmpty() || safe.match(user).hasMatch());
	}
	// The guided setup may ask for a password or to confirm the identity. Readings never do.
	QStringList ssh(bool ask = false) const {
		QStringList a = {"-T", "-C", "-o", ask ? "BatchMode=no" : "BatchMode=yes", "-o", "ConnectTimeout=8", "-o", "ServerAliveInterval=5", "-o", "ServerAliveCountMax=2",
		                 "-o", "ClearAllForwardings=yes", "-o", "ForwardAgent=no"};
		if (ask)
			a << "-o" << "StrictHostKeyChecking=ask" << "-o" << "NumberOfPasswordPrompts=1" << "-o" << "ControlPath=none";
		// The key made for Cachy Pulse can only start the agent, so the setup logs in another way.
		if (!key.isEmpty() && !(ask && key.endsWith("/cachy_pulse_ed25519")))
			a << "-i" << key << "-o" << "IdentitiesOnly=yes";
		if (!user.isEmpty())
			a << "-l" << user;
		return a << "--" << host;
	}
	static std::vector<Address> load(QSettings& s) {
		std::vector<Address> list;
		int n = s.beginReadArray("pcs");
		for (int i = 0; i < n; i++) {
			s.setArrayIndex(i);
			Address a{s.value("name").toString(), s.value("host").toString(), s.value("user").toString(), s.value("key").toString()};
			if (a.valid())
				list.push_back(a);
		}
		s.endArray();
		return list;
	}
	static void save(QSettings& s, const std::vector<Address>& list) {
		s.remove("pcs");
		s.beginWriteArray("pcs", int(list.size()));
		for (int i = 0; i < int(list.size()); i++) {
			s.setArrayIndex(i);
			s.setValue("name", list[i].name);
			s.setValue("host", list[i].host);
			s.setValue("user", list[i].user);
			s.setValue("key", list[i].key);
		}
		s.endArray();
	}
};

class Remote : public Machine {
public:
	enum State { Connecting, Live, Offline };
	enum Problem { None, Login, HostKey, Changed, NoAgent, OldAgent, Network };

private:
	Pulse reading{};
	std::vector<PulseProc> procs;
	std::vector<PulseGroup> groups;
	QHash<int, QString> users;
	QHash<int, std::pair<unsigned long long, QString>> commands;
	QByteArray in, errors;
	QObject scope; // Owns the timer and outlives no connection callback.
	QProcess* process = nullptr;
	QTimer retry;
	QElapsedTimer silence;
	std::deque<std::function<void(int)>> waiting;
	using Answer = std::function<void(QByteArray, QString)>;
	std::map<QString, Answer> asked; // Probes that have not answered yet
	QByteArray layout;
	bool greeted = false, known = false; // Known once a reading has arrived, so the login is right
	int refusals = 0, failures = 0, every = 1, level = 1;
	bool paused = false;

	template <size_t N> static void end(char (&s)[N]) {
		s[N - 1] = 0;
	}
	static int clamp(int n, int high) {
		return std::clamp(n, 0, high);
	}
	// The other PC is trusted no further than its readings: every count and string is bounded here.
	bool accept(const char* p, size_t size) {
		if (size < sizeof(Pulse))
			return false;
		auto next = std::make_unique<Pulse>();
		std::memcpy(next.get(), p, sizeof(Pulse));
		Pulse& s = *next;
		p += sizeof(Pulse);
		size -= sizeof(Pulse);
		if (s.np < 0 || s.ngroup < 0 || s.ngroup > PULSE_GROUPS || size_t(s.np) > size / sizeof(PulseProc) ||
		    size != s.np * sizeof(PulseProc) + s.ngroup * sizeof(PulseGroup))
			return false;
		std::vector<PulseProc> list(s.np);
		std::vector<PulseGroup> sets(s.ngroup);
		if (s.np)
			std::memcpy(list.data(), p, s.np * sizeof(PulseProc));
		if (s.ngroup)
			std::memcpy(sets.data(), p + s.np * sizeof(PulseProc), s.ngroup * sizeof(PulseGroup));
		for (auto& x : list) {
			end(x.name);
			if (x.group < -1 || x.group >= s.ngroup)
				x.group = -1;
		}
		for (auto& x : sets) {
			end(x.path);
			end(x.name);
		}
		end(s.model), end(s.load), end(s.kernel), end(s.hostname), end(s.boot_id);
		s.ngpu = clamp(s.ngpu, PULSE_GPUS);
		s.threads = clamp(s.threads, PULSE_CPUS);
		s.nsensor = clamp(s.nsensor, PULSE_SENSORS);
		s.ndisk = clamp(s.ndisk, PULSE_DISKS);
		s.nnet = clamp(s.nnet, PULSE_NETS);
		s.nmount = clamp(s.nmount, PULSE_MOUNTS);
		s.ngpuproc = clamp(s.ngpuproc, PULSE_GPU_PROCS);
		for (auto& x : s.gpus)
			end(x.name);
		for (auto& x : s.sensors)
			end(x.chip), end(x.label);
		for (auto& x : s.disks)
			end(x.name), end(x.model);
		for (auto& x : s.nets)
			end(x.name), end(x.addr);
		for (auto& x : s.mounts)
			end(x.dev), end(x.path), end(x.fs);
		for (int i = 0; i < s.ngpuproc; i++)
			if (s.gpuprocs[i].gpu < 0 || s.gpuprocs[i].gpu >= s.ngpu)
				s.gpuprocs[i--] = s.gpuprocs[--s.ngpuproc];
		reading = s;
		procs = std::move(list);
		groups = std::move(sets);
		reading.procs = procs.data();
		reading.groups = groups.data();
		if (commands.size() > 2 * s.np + 200) {
			QSet<int> alive;
			for (const auto& x : procs)
				alive.insert(x.pid);
			commands.removeIf([&](auto it) { return !alive.contains(it.key()); });
		}
		return true;
	}
	// The hardware the pages were built for. Another layout needs new pages.
	QByteArray shape() const {
		QByteArray b = QByteArray::number(reading.threads) + reading.model;
		for (int i = 0; i < reading.ngpu; i++)
			b += QByteArray("|") + reading.gpus[i].name;
		for (int i = 0; i < reading.nsensor; i++)
			b += QByteArray("/") + reading.sensors[i].chip + ':' + reading.sensors[i].label + reading.sensors[i].kind;
		return b;
	}
	void frame(uint32_t type, const char* p, uint32_t size) {
		if (type == WIRE_HELLO) {
			WireHello h{};
			std::memcpy(&h, p, std::min<size_t>(size, sizeof h));
			if (size != sizeof h || h.version != WIRE_VERSION || h.pulse != sizeof(Pulse) || h.proc != sizeof(PulseProc) || h.group != sizeof(PulseGroup))
				return fail(OldAgent, "The agent on that PC is from another version of Cachy Pulse. Install it again to update it.");
			uid = h.uid;
			hz = h.hz > 0 ? h.hz : 100;
			greeted = true;
			send(QString("every %1\nlevel %2\npause %3\n").arg(every).arg(level).arg(int(paused)));
		} else if (!greeted) {
			return;
		} else if (type == WIRE_USER && size > 4) {
			int32_t id;
			std::memcpy(&id, p, 4);
			users[id] = QString::fromUtf8(p + 4, std::min<uint32_t>(size - 4, 64));
		} else if (type == WIRE_COMMAND && size >= 12) {
			int32_t pid;
			uint64_t start;
			std::memcpy(&pid, p, 4);
			std::memcpy(&start, p + 4, 8);
			commands[pid] = {start, QString::fromUtf8(p + 12, std::min<uint32_t>(size - 12, 4096))};
		} else if (type == WIRE_SIGNALLED && size == 4 && !waiting.empty()) {
			int32_t result;
			std::memcpy(&result, p, 4);
			auto done = std::move(waiting.front());
			waiting.pop_front();
			done(result);
		} else if (type == WIRE_PROBES) {
			probes.clear();
			for (const QString& line : QString::fromUtf8(p, std::min<uint32_t>(size, 4096)).split('\n', Qt::SkipEmptyParts))
				probes[line.section(' ', 0, 0)] = line.section(' ', 1, 1);
		} else if (type == WIRE_PROBE && size >= 36) {
			int32_t result;
			std::memcpy(&result, p, 4);
			auto it = asked.find(QString::fromUtf8(p + 4, qstrnlen(p + 4, 32)));
			if (it == asked.end())
				return;
			Answer done = std::move(it->second);
			asked.erase(it);
			done(QByteArray(p + 36, std::min<uint32_t>(size - 36, 1 << 20)), result == WIRE_PROBE_MISSING ? "It is not installed on that PC."
			                                                                  : result == WIRE_PROBE_LATE ? "It took too long and was stopped."
			                                                                  : result == 127 || result == 126 ? "It could not be started there. It needs python3."
			                                                                  : result ? QString("It failed there with code %1.").arg(result) : QString());
		} else if (type == WIRE_SAMPLE) {
			if (!accept(p, size))
				return fail(OldAgent, "The agent sent a reading that makes no sense. Install it again.");
			silence.restart();
			failures = refusals = 0;
			known = true;
			const QByteArray now = shape();
			const bool fresh = now != layout;
			layout = now;
			state = Live;
			problem = None;
			message.clear();
			if (sampled)
				sampled(fresh);
		}
	}
	void parse() {
		qsizetype at = 0;
		QProcess* const mine = process;
		while (process == mine && in.size() - at >= qsizetype(sizeof(WireHead))) {
			WireHead h;
			std::memcpy(&h, in.constData() + at, sizeof h);
			if (std::memcmp(h.magic, WIRE_MAGIC, 4)) {
				if (greeted)
					return fail(Network, "The connection carried something other than readings.");
				at++; // A login script may print a greeting first.
				if (at > 65536)
					return fail(NoAgent, "That PC answered, but not with readings.");
				continue;
			}
			if (h.size > WIRE_LIMIT)
				return fail(Network, "The connection carried something other than readings.");
			if (in.size() - at < qsizetype(sizeof h + h.size))
				break;
			frame(h.type, in.constData() + at + sizeof h, h.size);
			if (process != mine)
				return;
			at += sizeof h + h.size;
		}
		in.remove(0, at);
	}
	void send(const QString& text) {
		if (process && process->state() == QProcess::Running)
			process->write(text.toUtf8());
	}
	void drop() {
		if (!process)
			return;
		QProcess* old = process;
		process = nullptr;
		old->disconnect();
		old->closeWriteChannel();
		old->terminate();
		QObject::connect(old, &QProcess::finished, old, &QObject::deleteLater);
		if (old->state() == QProcess::NotRunning)
			old->deleteLater();
		in.clear();
		greeted = false;
	}
	void fail(Problem why, const QString& text) {
		drop();
		state = Offline;
		problem = why;
		message = text;
		auto lost = std::move(waiting);
		waiting.clear();
		for (auto& done : lost)
			done(-2);
		auto unanswered = std::move(asked);
		asked.clear();
		for (auto& [id, done] : unanswered)
			done({}, "The connection was lost.");
		// Only trouble that may pass by itself is worth trying again unasked. Repeated refused
		// logins could get this PC locked out.
		if (why == Network) {
			const int waits[] = {2, 5, 10, 30};
			retry.start(waits[std::min(failures++, 3)] * 1000);
		} else if (known && (why == Login || why == NoAgent) && refusals++ < 10) {
			// It worked before, so that PC is probably still starting up.
			message += " Trying again automatically.";
			retry.start(30000);
		}
		if (changed)
			changed();
	}
	void finished(int code) {
		QString text = QString::fromUtf8(errors).trimmed();
		if (text.contains("booting up") || text.contains("shut down") || text.contains("going down"))
			return fail(Network, "That PC is starting or shutting down.");
		if (text.contains("Permission denied"))
			return fail(Login, "The login was refused. This PC's key is not accepted for that user.");
		if (text.contains("Host key verification failed") || text.contains("HOST IDENTIFICATION HAS CHANGED"))
			return fail(text.contains("HAS CHANGED") ? Changed : HostKey, text.contains("HAS CHANGED") ? "That PC's identity is not the one seen before. Find out why before you connect."
			                                                  : "That PC's identity has not been confirmed yet.");
		if (text.contains("Connection refused") && !known)
			return fail(Network, "That PC answers, but its SSH server is not running.");
		if (code == 127 || text.contains("No such file") || text.contains("Unknown command") || text.contains("not found"))
			return fail(NoAgent, "The login works, but the agent is not installed there yet.");
		fail(Network, text.isEmpty() ? QString("The connection ended.") : text.section('\n', -1).left(300));
	}

public:
	Address address;
	State state = Connecting;
	Problem problem = None;
	QString message;
	std::function<void(bool fresh)> sampled; // A reading arrived. Fresh when the pages must be built anew.
	std::function<void()> changed;           // Connection state
	QMap<QString, QString> probes;           // Installed there: name and version

	explicit Remote(const Address& a) : Machine(reading), address(a) {
		id = a.host;
		name = a.title();
		retry.setSingleShot(true);
		QObject::connect(&retry, &QTimer::timeout, &scope, [this] { start(); });
	}
	~Remote() {
		QProcess* old = process;
		if (!old)
			return;
		process = nullptr;
		old->disconnect();
		old->closeWriteChannel();
		old->terminate();
		if (!old->waitForFinished(500))
			old->kill();
		old->waitForFinished(200);
		delete old;
	}
	void start() {
		retry.stop();
		drop();
		asked.clear();
		errors.clear();
		state = Connecting;
		message.clear();
		process = new QProcess;
		QProcess* const mine = process;
		QObject::connect(mine, &QProcess::readyReadStandardOutput, &scope, [this, mine] {
			if (process != mine)
				return;
			in += mine->readAllStandardOutput();
			parse();
		});
		QObject::connect(mine, &QProcess::readyReadStandardError, &scope, [this, mine] { errors = (errors + mine->readAllStandardError()).right(4000); });
		QObject::connect(mine, &QProcess::finished, &scope, [this, mine](int code) {
			errors += mine->readAllStandardError();
			if (process == mine)
				finished(code);
		});
		QObject::connect(mine, &QProcess::errorOccurred, &scope, [this, mine](QProcess::ProcessError e) {
			if (e == QProcess::FailedToStart && process == mine)
				fail(NoAgent, "The ssh program could not be started on this PC.");
		});
#ifdef PULSE_TEST
		if (address.host == "agent") // Talk to the agent directly, without SSH.
			mine->start("./" WIRE_AGENT, QStringList());
		else
#endif
			mine->start("ssh", address.ssh() << "exec ~/.local/bin/" WIRE_AGENT);
		silence.start();
		if (changed)
			changed();
	}
	// Seconds since the last reading
	double quiet() const {
		return silence.isValid() ? silence.elapsed() / 1000. : 0;
	}
	void setInterval(int seconds) {
		if (every != seconds)
			send(QString("every %1\n").arg(every = seconds));
	}
	void setLevel(int detail) {
		if (level != detail)
			send(QString("level %1\n").arg(level = detail));
	}
	void setPaused(bool on) {
		if (paused != on)
			send(QString("pause %1\n").arg(int(paused = on)));
	}
	// Runs an installed probe there. The answer comes later, or an explanation why there is none.
	void probe(const QString& id, Answer done) {
		if (state != Live || !process)
			return done({}, "Not connected.");
		asked[id] = std::move(done);
		send("probe " + id + "\n");
	}
	bool local() const override {
		return false;
	}
	QString command(int pid, unsigned long long start) const override {
		auto it = commands.constFind(pid);
		return it != commands.constEnd() && it->first == start ? it->second : QString();
	}
	QString user(int uid) const override {
		return users.value(uid, QString::number(uid));
	}
	void signal(int pid, unsigned long long start, int sig, std::function<void(int)> done) override {
		if (state != Live || !process)
			return done(-2);
		waiting.push_back(std::move(done));
		send(QString("signal %1 %2 %3\n").arg(pid).arg(start).arg(sig));
	}
};
