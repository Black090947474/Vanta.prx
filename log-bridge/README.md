# vanta_log.prx — opt-in debug log bridge

A standalone GoldHEN plugin that uploads the Rocket League bot's debug log to a
log page run by the developer (Cloudflare), **only if the player opts in**. It does not touch the cheat's code.

- **Off by default.** On first run it writes `/data/GoldHEN/vanta_log.ini` with
  `opt_in=0` and shows "logging is OFF". Nothing is sent until the player sets
  `opt_in=1` themselves.
- **Asleep in matches.** It sends about 20 seconds after the game starts and at the end of each
  match. When a match begins it sleeps for 285 seconds without waking up, then looks at the new
  log lines every 10 seconds until the end. A match that ends early is sent with the next one.
- **Switch.** `;vanta_log=1` in `/data/GoldHEN/plugins.ini` turns it on, `;vanta_log=0` turns it off.
  GoldHEN skips lines that start with `;`. Without that line, `opt_in` in `vanta_log.ini` decides.
- **Never silent.** It says at every game start whether it is on or off. Every send shows an on-screen notification.
- **HWID, keys and codes are stripped** before anything leaves the console
  (`telemetry_core.c`, unit-tested on PC).
- Logs are deleted after about 14 days. The address can be changed in the ini (`webhook=`).

## Honest status
The networking in `net.c` was written **without a console to test on**. It will
almost certainly need fixing once it runs on real hardware — treat the first
builds as debugging material, not a finished tool. The redaction core is tested;
the upload path is not.

## Install
Copy `vanta_log.prx` to `/data/GoldHEN/plugins/` and add it to `plugins.ini`.
