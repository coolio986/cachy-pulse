CC ?= cc
CXX ?= c++
CFLAGS ?= -O2 -Wall -Wextra
CXXFLAGS ?= -O2 -Wall -Wextra
# Needed whatever flags a distribution sets.
override CFLAGS += -std=c11
override CXXFLAGS += -std=c++17 -fPIC
PKG_CONFIG ?= pkg-config
PREFIX ?= $(HOME)/.local
BINDIR = $(PREFIX)/bin
DATADIR = $(PREFIX)/share
PUMP = $(DESTDIR)$(DATADIR)/cachy-pulse/plugins/pump
APPS = $(DESTDIR)$(DATADIR)/applications
HEADERS = theme.h history.h widgets.h overview.h processor.h graphics.h processes.h sensors.h \
          system.h plugins.h settings.h stalls.h past.h flight.h alerts.h remote.h setup.h wizard.h view.h wire.h plugin.h
AGENT = agent.c sampler.c pressure.c sampler.h wire.h agent-install.sh agent-setup.sh cachy-pulse-agent
SOURCES = test.py agent-test.py pulse.c agent.c agent-install.sh agent-setup.sh desktop.cpp $(HEADERS) sampler.c recorder.c pressure.c sampler.h Makefile README.md \
          cachy-pulse.desktop.in cachy-pulse-terminal.desktop.in

.PHONY: all install clean check check-pump
all: cachy-pulse cachy-pulse-gui cachy-pulse-agent plugins/pump/pump.so

sampler.o: sampler.c sampler.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ sampler.c

recorder.o: recorder.c sampler.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ recorder.c

pressure.o: pressure.c sampler.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ pressure.c

cachy-pulse: pulse.c sampler.o recorder.o pressure.o sampler.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ pulse.c sampler.o recorder.o pressure.o $(LDLIBS) -lm

# Runs on the PCs that are watched. agent-setup.sh builds it there, or uses this copy where there is no compiler.
cachy-pulse-agent: agent.c wire.h sampler.o pressure.o sampler.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ agent.c sampler.o pressure.o $(LDLIBS) -lm

QT = $(shell $(PKG_CONFIG) --cflags Qt6Widgets)
QTLIBS = $(shell $(PKG_CONFIG) --libs Qt6Widgets)
cachy-pulse-gui: desktop.cpp $(HEADERS) sampler.o recorder.o pressure.o sampler.h
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(QT) $(LDFLAGS) -o $@ desktop.cpp sampler.o recorder.o pressure.o $(QTLIBS) $(LDLIBS) -lm

# Renders every page off screen into shots/ and exits. See README.md.
gui-test: desktop.cpp $(HEADERS) sampler.o recorder.o pressure.o sampler.h
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -DPULSE_TEST $(QT) $(LDFLAGS) -o $@ desktop.cpp sampler.o recorder.o pressure.o $(QTLIBS) $(LDLIBS) -lm

install: all $(SOURCES)
	install -d "$(DESTDIR)$(BINDIR)" "$(APPS)"
	install -d "$(DESTDIR)$(DATADIR)/cachy-pulse-agent"
	install -m644 $(AGENT) "$(DESTDIR)$(DATADIR)/cachy-pulse-agent/"
	install -m755 cachy-pulse cachy-pulse-gui "$(DESTDIR)$(BINDIR)/"
	install -Dm644 plugins/pump/pump.so "$(DESTDIR)$(PREFIX)/lib/cachy-pulse/plugins/pump.so"
	install -d "$(PUMP)/driver"
	install -m644 $(addprefix plugins/pump/,install.sh pump-control pump-control.service.in README.md) "$(PUMP)/"
	install -m644 $(addprefix plugins/pump/driver/,nct6687.c Kbuild dkms.conf LICENSE README.md) "$(PUMP)/driver/"
	install -Dm644 cachy-pulse.svg "$(DESTDIR)$(DATADIR)/icons/hicolor/scalable/apps/cachy-pulse.svg"
	install -Dm644 LICENSE "$(DESTDIR)$(DATADIR)/licenses/cachy-pulse/LICENSE"
	{ cat cachy-pulse.desktop.in && printf 'Exec="%s/cachy-pulse-gui"\n' "$(BINDIR)"; } > "$(APPS)/cachy-pulse.desktop"
	{ cat cachy-pulse-terminal.desktop.in && printf 'Exec=konsole -e "%s/cachy-pulse"\n' "$(BINDIR)"; } > "$(APPS)/cachy-pulse-terminal.desktop"

# Optional page that controls the pump header. Cachy Pulse runs without it. See plugins/pump/README.md.
plugins/pump/pump.so: plugins/pump/pump.cpp plugin.h theme.h
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fvisibility=hidden -shared -Wl,--no-undefined $(shell $(PKG_CONFIG) --cflags Qt6Widgets Qt6Network) $(LDFLAGS) -o $@ $< $(shell $(PKG_CONFIG) --libs Qt6Widgets Qt6Network)

# The service and the page against a simulated board.
check-pump: gui-test cachy-pulse-agent plugins/pump/pump.so
	python3 plugins/pump/test.py ./gui-test

# Terminal key test, a short recording, then every desktop page rendered off screen into shots/.
check: cachy-pulse cachy-pulse-agent gui-test
	python3 test.py
	python3 agent-test.py
	mkdir -p shots/state
	./cachy-pulse --record --dir shots/state > /dev/null & pid=$$!; sleep 6; kill $$pid; wait $$pid
	CACHY_PULSE_PLUGINS=/nonexistent CACHY_PULSE_STATE=shots/state QT_QPA_PLATFORM=offscreen ./gui-test
	@ls shots/*.png

clean:
	$(RM) cachy-pulse cachy-pulse-gui cachy-pulse-agent gui-test plugins/pump/pump.so sampler.o recorder.o pressure.o
