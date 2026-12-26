# Cachy Pulse

Cachy Pulse monitors your Linux system from a desktop window or a terminal. The window can also watch other Linux PCs over SSH, one tab each. Both read procfs, sysfs and the installed NVIDIA driver library as your normal user. The optional flight recorder is the only part that runs in the background.

![Overview page](docs/overview.png)

## Install

Download a package from [Releases](https://github.com/coolio986/cachy-pulse/releases). All are for 64-bit Intel and AMD PCs.

| System | File | Command |
| --- | --- | --- |
| Debian 12+, Ubuntu 24.04+ | `.deb` | `sudo apt install ./cachy-pulse_*.deb` |
| Fedora 43+ | `.rpm` | `sudo dnf install ./cachy-pulse-*.rpm` |
| openSUSE Tumbleweed | `.rpm` | `sudo zypper install --allow-unsigned-rpm ./cachy-pulse-*.rpm` |
| Arch, CachyOS | `.pkg.tar.zst` | `sudo pacman -U ./cachy-pulse-*.pkg.tar.zst` |
| Others with glibc 2.36+ | `.AppImage` | `chmod +x Cachy_Pulse-*.AppImage`, then run it |

The packages declare what they need, and the AppImage brings its own Qt. Each one is installed and started on clean systems before a release. With the AppImage, use `--terminal` for the terminal monitor.

## Build from source

Use Make, C and C++17 compilers, pkg-config and the Qt 6 Widgets and Network development files (`qt6-base` on CachyOS, `qt6-base-dev` on Debian and Ubuntu, `qt6-qtbase-devel` on Fedora). Run these commands from the source directory as your regular user.

```sh
make
make install
```

Open Plasma's application launcher and search for **Cachy Pulse** to open the desktop window or **Cachy Pulse Terminal** to open the terminal monitor in Konsole. You can also launch either executable directly.

```sh
~/.local/bin/cachy-pulse-gui
~/.local/bin/cachy-pulse
```

For a terminal-only build, run `make cachy-pulse`. This target needs only Make, a C compiler and libc.

## Desktop window

The header applies to every page. Pick how much time the graphs show (one minute to one hour), how often readings are taken, and pause or resume. Hover any graph to read the values at that moment. The alert button shows how many rules are firing and opens the Alerts page.

| Page | What it shows |
| --- | --- |
| Overview | CPU temperature and load, memory with cache and compressed swap, each logical CPU, graphics adapters, network, disk, pressure and the busiest programs |
| Processor | Load of every logical CPU over time, present load and clock per CPU, time split between programs, kernel and I/O wait, clock speed and chiplet temperatures |
| Graphics | Utilization, video memory, power, temperature, fan and clock per adapter, and GPU % and video memory by program |
| Processes | Every process as a list, a parent and child tree or grouped by name, with a detail panel for the selected one |
| Pressure | How long work was stalled for CPU, memory or disk, which service or application waited, the likely cause, and a log of past events |
| Sensors | Every hardware sensor with its lowest and highest reading this session, the driver's limits and a trend |
| Storage and network | Space per filesystem, and activity per physical disk and network interface |
| Flight recorder | Control of the background recorder and a review of what each recording captured before it ended |
| Alerts | Threshold rules and a log of what fired |

### Other PCs

Each PC has a tab along the top. The open page stays the same when you change tabs, so PCs are easy to compare. Every connected PC keeps its own hour of history, alert limits and pressure log while you look at another. `○` marks a tab that is not connected and `▲` one with an alert.

**Add PC** opens a wizard. It explains what will happen before anything does, and changes nothing on either PC until its last step:

1. **Which PC.** Its address and a user there, with help for finding the address and starting its SSH server.
2. **Check.** Tests the connection without sending a password, and says what to do if something is in the way.
3. **Permissions.** You choose whether this PC may also end programs there, and see every file that will be added.
4. **Install.** You compare the other PC's fingerprint with the one on its own screen, then log in with your usual SSH key or that user's password. The agent, a small program without Qt, goes to `~/.local/bin/cachy-pulse-agent` there. It is built on the spot if that PC has a C compiler, and copied ready-made if not. The new key is then tested.

The other PC does not need Cachy Pulse itself, and no administrator rights are used. Choose **Set it up manually** in the wizard to enter the address, user and an SSH key file of your own.

The other PC needs a running SSH server and `tar`. Right-click a tab to reconnect, edit or remove it, or to remove it and uninstall the agent and its key there.

How this is kept safe:

- Passwords go straight to `ssh` and are never saved or logged.
- Setup makes a key of its own, `~/.ssh/cachy_pulse_ed25519`. The other PC accepts it for starting the agent and nothing else: no shell, files, terminal or forwarding. Whoever steals it can see that PC's readings, including the command lines of its programs, but cannot take the PC over.
- Unless you tick the box during setup, the other PC also refuses to end or suspend programs. To change this later, uninstall there and set it up again.
- A PC whose identity has changed is not connected to, and no button skips that.
- The agent opens no port, starts nothing at boot, runs as the login user and exits when the connection closes. Use an ordinary user, not root.
- Keep SSH on your own network or VPN. Cachy Pulse never needs its port forwarded on a router.

PCs that you added with a key of your own keep working. That key usually allows a full login. To switch such a PC to a restricted one, remove its tab and add it again with the wizard.

- A PC that restarts is picked up again by itself, as long as its SSH service starts at boot (`systemctl is-enabled sshd`). No other service is needed there. Lost connections are retried without end, at most 30 seconds apart. A refused login is retried only if that PC had connected before, and ten times at most, to avoid lockouts.
- Terminate, Force stop and Suspend act on the other PC and work for the login user's processes.
- The flight recorder controls and shows this PC only.
- Times on graphs are this PC's, taken when each reading arrives.

### Plugins

Extras for particular hardware are published on their own, at [cachy-pulse-plugins](https://github.com/coolio986/cachy-pulse-plugins). **Settings** at the bottom left, then **Plugins**, lists them and installs, updates, sets up and removes them. Cachy Pulse runs the same without any.

- Getting plugins from GitHub is off until you switch on **Get plugins from GitHub** there. After that, only **Check now** and **Install** contact it. The last list is kept, with its date.
- Downloads use HTTPS, and a plugin is installed only if its SHA-256 checksum matches the list. The page shows the confirmed checksum.
- A plugin runs as part of Cachy Pulse with your rights. It is installed for your user only, in `~/.local/share/cachy-pulse/plugins`. One that needs a driver or service asks for an administrator password in a separate step.
- One plugin file works with every package of Cachy Pulse, the AppImage included. A plugin made for another version is skipped.
- Most plugins show green, yellow and red lights beside their name and a red mark on the tab of a PC in trouble. A light that turns red also raises a notification, if those are on.
- Those plugins work on other PCs too. Their part for that PC goes along when you add it. For PCs you already watch, choose **Update that PC** on the plugin's page, or right-click a tab. This updates every connected PC that needs it, checks that the new version answers, and shows the result for each.
- **Install from file** takes a downloaded plugin, for a PC without internet access.

The repository of the plugins describes how to write one.

### Processes

Filter by name, PID or command line. Sort by any column. Tick **Only mine** to hide other users' processes and **Kernel threads** to include kernel threads. Select a process to see its owner, parent, running time, command line and its own CPU and memory graphs.

**Terminate** asks the program to close. **Force stop** ends it at once without letting it save. **Suspend** freezes it until you choose **Resume**. Terminate and Force stop ask for confirmation first. These work on your own processes. The same actions are in the right-click menu, along with copying the PID or command line.

### Ignoring a PC

Right-click the tab of a PC, This PC included, and choose **Ignore warnings from this PC**. It then gets no mark on its tab and raises no notifications. Its pages still show every light and alert, so you can look when you want to.

### One window

Starting Cachy Pulse while it runs, also when it is hidden in the tray, shows the window that is there. If you start another version, such as after an update, the running copy ends and the new one takes its place. History that is held in memory starts afresh then.

### Damaged files on Btrfs

When Btrfs has corruption errors on record, **Drive health** explains them and offers **Check all data** for This PC. It starts a Btrfs scrub, asks for the administrator password, and then lists each damaged file with the steps to get it back. When nothing is damaged any more, **Reset the count** clears the old errors. The commands are part of Cachy Pulse. A plugin can only ask for one of them, and never on another PC.

### Order of the pages

Drag a page in the list on the left to move it, or right-click it to move it up, down or back to the original order. The order is kept for the next start and is the same for every PC. A new plugin appears at the end.

### History of a selected period

Drag across a load, pressure, temperature, memory or GPU graph, or click one moment on it. The History page opens with that period: averages and peaks, CPU and GPU temperature, the speed of every fan that turns, and the programs that ran then with their average and peak CPU, GPU and memory, including programs that have since exited. The view stands still while readings continue. Drag again on its graph to narrow the period, click a program to draw it on the graph, or switch to another graph for the same period.

History reaches back 3,600 readings, one hour at one reading per second. It is held in memory and is gone when Cachy Pulse quits. Idle programs using under 150 MiB are left out. For CPU, 100 % is one logical CPU. Fan speeds appear when the driver of your board reports them; the one that the Fan control plugin sets up does.

### Pressure

Pressure is the share of time in which some work was ready but had to wait. High CPU pressure does not always mean the machine is full: a service with its own CPU limit is paused when it reaches that limit, and the kernel counts the pause as pressure even while other CPUs sit idle. The page tells these cases apart from the kernel's per-service counters. **Held at limit** shows how often a limit paused the group.

An event is logged when the ten second average reaches 10 % and closes below 5 %, with the cause at its peak. Events are kept in `pressure-events.tsv` beside the recordings. They are only logged while Cachy Pulse is running, so turn on **Keep running in the tray** to catch everything. The flight recorder also writes the most stalled group for each kind on every line.

The **CPU wait** column under Processes shows how long each program's threads queued for a CPU.

### Alerts and tray

Each rule has a switch and a limit. A rule fires after three samples in a row beyond its limit and clears after three samples back within it, so a single spike stays quiet. Firing raises a desktop notification and adds a line to the event log. Limits and switches are remembered.

The tray icon shows the CPU temperature. Click it to show or hide the window. Under **Settings**, turn on **Keep running in the tray when the window is closed** to keep alerts active after closing the window. Quit from the tray menu or with Ctrl+Q.

### Keyboard

| Key | Action |
| --- | --- |
| Ctrl+1 to Ctrl+9, Ctrl+0 | Open one of the first ten pages, counted from the top |
| Esc | Leave History and return to the graph you came from |
| Ctrl+Tab, Ctrl+Shift+Tab | Next or previous PC |
| Ctrl+, | Settings |
| Ctrl+F | Jump to the process filter |
| Ctrl+P | Pause or resume |
| Ctrl+Q | Quit |

## Flight recorder

The recorder writes one line of readings per second to a CSV file and forces each line through to the drive before continuing. After a freeze or hard reset, the last line on disk is at most one second older than the failure.

Start it from the **Flight recorder** page. **Start recording** runs it now. **Record whenever I am logged in** also starts it at every login. Both use a systemd user service, `cachy-pulse-recorder.service`, which the page writes to `~/.config/systemd/user` the first time you use it. The recorder keeps running after you close the window.

The page lists recordings newest first and says how each ended. **Cut off, no clean shutdown** marks a file that has no end marker and comes from an earlier boot: the machine went down while it was being written. Select a recording to see its last sample, the highest readings of its final minute and graphs of its final fifteen minutes. Where the kernel reports why the previous boot ended, that line appears on the page too.

Files are in `~/.local/state/cachy-pulse` (or `$XDG_STATE_HOME/cachy-pulse`). A new file starts after 24 hours of samples, and the 30 most recent files are kept. Each line holds the time, CPU and memory module temperatures, load, memory, pressure, each adapter's temperature, load, power and video memory, network and disk rates, and the busiest program by CPU and by memory.

Forcing every sample to the drive causes a small, steady amount of writing. Leave the recorder off when you are not chasing a fault.

You can also run the recorder by hand.

```sh
cachy-pulse --record                     # default folder, one sample per second
cachy-pulse --record --dir DIR --interval 5
```

## Terminal controls

| Key | Action |
| --- | --- |
| P | Switch between the overview and process list |
| M | Sort processes by CPU usage or resident memory |
| Space | Pause or resume |
| + / − | Change the refresh interval |
| Q | Quit |

Use `cachy-pulse --once` to print a snapshot.

## Reading the monitor

- CPU temperature uses the control sensor (Tctl) where available. CCD1 and CCD2 report individual chiplet temperatures. Peak tracks the highest sampled CPU temperature in this session.
- CPU busy is averaged across logical CPUs. In the process view, 100% represents one busy logical CPU. Memory per process is resident memory, which includes shared pages and can count the same memory in several processes.
- Memory in use subtracts the kernel's available memory estimate from total memory. Cache is memory the kernel can reclaim. Where swap lives on compressed RAM, the Memory card shows the compression ratio.
- Pressure reports Linux pressure stall averages over ten seconds: the share of time at least one task waited for CPU, memory or I/O.
- Network and disk totals cover physical devices. Virtual interfaces, loopback and compressed RAM disks are excluded. Per-process disk rates are readable only for your own processes.
- Graphics readings come from Linux hwmon and DRM. For NVIDIA, Cachy Pulse loads the installed driver's management library for utilization, video memory, power, fan, and GPU % and video memory per program. For AMD and Intel adapters the per-program figures come from the kernel and cover only your own programs. GPU % per program is a five second average, because the driver reports short samples in which programs take turns. Set `CACHY_PULSE_NO_NVML=1` to use Linux counters alone. Missing readings show a dash.
- Temperature and percentage graphs use fixed scales of 0–100. Rate, power and clock graphs scale to the highest value in view. A status word and triangle mark readings beyond a limit, so colour is never the only cue.

## Test

`wizard-test.sh` clicks through the Add PC wizard in a container. `./remote-test.sh debian:13` sets up a throwaway SSH server in Docker and checks what the restricted key can and cannot do. `make check` drives the terminal monitor through its keys in a pseudo-terminal, checks the agent's readings and signals, records for a few seconds, then renders every page of the desktop window without a display into `shots/*.png` so you can look at them.

```sh
make check
```

## Rebuild or remove

Run `make install` in this folder to rebuild and reinstall after editing the source. To uninstall, remove any plugin under Settings, Plugins, then stop the recorder from its page (or run `systemctl --user disable --now cachy-pulse-recorder.service` and delete that unit from `~/.config/systemd/user`), remove both executables from `~/.local/bin`, the folders `~/.local/share/cachy-pulse` `~/.local/share/cachy-pulse-agent` and the two entries `cachy-pulse.desktop` and `cachy-pulse-terminal.desktop` from `~/.local/share/applications`. Recordings stay in `~/.local/state/cachy-pulse` until you delete them.

## Release

GitHub Actions builds every package on each push (`.github/workflows/build.yml`). To publish a release, set the number in `VERSION`, commit, then push a tag such as `v1.0.1`.

## License

MIT, see `LICENSE`.
