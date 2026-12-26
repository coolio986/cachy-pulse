# Pump plugin

Adds a **Pump** page to Cachy Pulse on MSI boards with a Nuvoton NCT6687D, such as the MAG X670E TOMAHAWK WIFI.
A small root service (`pump-control daemon`) writes to the header. The page and the command line talk to it.

## Set up

In Cachy Pulse, open **Settings** at the bottom left, then **Plugins**, and choose **Set up**. It asks for an administrator password. By hand, from this folder:

```sh
sudo sh install.sh            # undo with: sudo sh install.sh remove
```

Setup uses the `nct6687` driver if one is installed, for example the AUR package `nct6687d-dkms-git`. Otherwise it builds the copy in `driver/` with DKMS, which rebuilds it after kernel updates. That needs `dkms` and your kernel's headers. The kernel's own `nct6683` driver can only read this chip, so it is blacklisted.

The service then starts with the PC. Until you choose a speed, the BIOS stays in control. **Remove** undoes all of this. Do that before uninstalling Cachy Pulse, because the service keeps running without it.

## Command line

```sh
pump-control                        # all headers
pump-control fixed 100
pump-control curve 40:60 60:80 75:100
pump-control auto                   # back to the BIOS
pump-control header 1               # control another header
```

An ARCTIC Liquid Freezer II has one cable for pump, radiator fans and VRM fan, so the header changes all three. Set the header to PWM, not DC, in the BIOS.

## Safety

- Never below 30 %.
- 100 % from 92 °C until the CPU is below 85 °C, when the temperature cannot be read, or when a header that was turning reports 0 RPM.
- If the service stops or crashes, the BIOS takes over: at once on a normal stop, within 15 seconds otherwise.
- The service runs without Cachy Pulse, so closing the window does not change the speed.

`make check-pump` tests the service and the page on a simulated board.
