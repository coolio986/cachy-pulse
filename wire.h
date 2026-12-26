#ifndef CACHY_PULSE_WIRE_H
#define CACHY_PULSE_WIRE_H
// What cachy-pulse-agent and the desktop window say to each other over an SSH connection.
//
// The agent writes frames: a WireHead, then size bytes. Structures travel as they lie in memory, so
// both ends must be built from the same sampler.h. WireHello carries the sizes to catch a mismatch.
// Raise WIRE_VERSION whenever a change keeps the sizes but alters the meaning.
//
// The window writes lines to the agent's standard input:
//   every SECONDS          time between readings
//   level 1|2              process detail, see pulse_tick
//   pause 0|1
//   probe ID               run the installed probe with this name, see below
//   signal PID START SIG   SIG by number, only TERM, KILL, STOP and CONT. START guards against a reused PID.
// A probe is the part of a plugin that reads something on the PC, such as the health of its drives. The agent runs
// only files that agent-setup.sh put in WIRE_PROBES_DIR, without arguments, so the window cannot make it run anything else.
// The agent exits when its standard input closes, so nothing is left behind after a lost connection.
#include <stdint.h>

#define WIRE_MAGIC "CPA:"
#define WIRE_VERSION 1
#define WIRE_AGENT "cachy-pulse-agent"
#define WIRE_PROBES_DIR ".local/share/cachy-pulse-agent/probes"
enum {
	WIRE_HELLO = 1,  // WireHello
	WIRE_USER,       // int32 uid, then its name
	WIRE_COMMAND,    // int32 pid, uint64 start, then the command line. Sent once per program.
	WIRE_SAMPLE,     // Pulse, then np PulseProc, then ngroup PulseGroup
	WIRE_SIGNALLED,  // int32 errno, or -1 when the process had already gone. One per signal line, in order.
	WIRE_PROBES,     // One line per installed probe: its name, a space, its version. Sent once, after the greeting.
	WIRE_PROBE,      // int32 result, char[32] name, then what the probe printed. The result is its exit code or:
	WIRE_LIMIT = 64 * 1024 * 1024
};
enum { WIRE_PROBE_MISSING = -1, WIRE_PROBE_LATE = -2, WIRE_PROBE_LARGE = -3, WIRE_PROBE_BROKEN = -4 };
typedef struct {
	char magic[4];
	uint32_t type, size;
} WireHead;
typedef struct {
	uint32_t version, pulse, proc, group;
	int32_t uid, hz;
} WireHello;
#endif
