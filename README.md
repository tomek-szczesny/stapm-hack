# stapm-hack

A small Linux userspace controller for AMD Ryzen Mobile that dynamically adjusts
the STAPM time constant ("tau") via [RyzenAdj](https://github.com/FlyGoat/RyzenAdj) /
`libryzenadj`.

## The idea

AMD Ryzen Mobile CPUs use STAPM (Skin Temperature Aware Power Management) to
limit sustained power consumption. Internally, STAPM tracks an accumulated/averaged
power value over a time window controlled by **tau** (the STAPM time constant).
A larger tau makes this average react slowly; a smaller tau makes it react quickly.

On the test system (Ryzen 7 5700U / Lucienne), the slow PPT limit is 25 W while
the STAPM limit is 15 W. That means the CPU can briefly draw power closer to the
slow/fast PPT limits, but as the STAPM average catches up to 15 W, power is
pulled back down. After that, the average also takes a long time to decay before
another burst is allowed.

`stapm-hack` modifies tau in real time to influence this averaging behavior:

- **Under load**: while the CPU is drawing significant power, tau is kept at the
  maximum. This makes the accumulated average rise as slowly as possible, allowing
  the higher-power burst to last longer.
- **During cooldown**: when fast PPT power drops below 80% of the accumulated STAPM
  value, the controller enters a cooldown state and reduces tau to `2` seconds.
  This makes the STAPM average decay much faster, so the budget recovers sooner.
  It returns to load state when fast PPT power rises above the STAPM value.

The effect is not a firmware power-limit increase; it is a runtime manipulation
of how quickly the STAPM averaging window reacts.

## How it works

The controller polls the Ryzen SMU PM table through `libryzenadj`:

- **Load state (default)**: polled every 1000 ms. STAPM tau is set to `1000`
  (SMU may clamp to its maximum).
- **Cool state**: polled every 100 ms. STAPM tau is set to `2` seconds.

State transitions use hysteresis to avoid frequent switching:

- Enter **cool** when `PPT_FAST_VALUE < 0.8 * STAPM_VALUE`.
- Leave **cool** / enter **load** when `PPT_FAST_VALUE > STAPM_VALUE`.

SMU writes are only issued when the target tau changes.

## Status

Experimental. Tested on an AMD Ryzen 7 5700U (Lucienne). Other Ryzen Mobile
systems supported by RyzenAdj may work, but behavior depends on SMU/PM table
support and firmware.

`set_stapm_time` may report SMU rejection (`set_rc = -4`) on some systems while
still applying/capping the value; the controller logs the return code but does
not treat it as fatal.

## Requirements

- Linux
- AMD Ryzen Mobile system supported by RyzenAdj/libryzenadj
- Root access (SMU / PCI config / `/dev/mem` or `ryzen_smu` kernel module access)
- `libryzenadj` and its headers installed
- A C compiler (`cc`/`gcc`/`clang`) and `make`

## Build

```sh
make
```

## Run manually

```sh
sudo ./stapm-hack
```

The program logs tab-separated status lines to stdout (suitable for `journalctl`
when run as a service):

```text
ts	ctrl	stapm_W	ppt_slow_W	ppt_fast_W	target_tau_s	set_rc
```

## Install as a systemd service

```sh
make
sudo make install
```

This installs:

- `/usr/sbin/stapm-hack`
- `/etc/systemd/system/stapm-hack.service`

Then runs `systemctl daemon-reload`, enables the service, and restarts it.

Check status/logs:

```sh
systemctl status stapm-hack.service
journalctl -u stapm-hack.service -f
```

## Uninstall

```sh
sudo make uninstall
```

This stops/disables the service and removes the installed binary and unit file.

## Notes

- This tool modifies SMU power-management behavior at runtime. Use at your own risk.
- It is intended as an experiment/workaround for systems where STAPM tau can be
  adjusted but normal power limits are firmware-constrained.
