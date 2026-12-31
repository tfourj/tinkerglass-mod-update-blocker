# Update Blocker (`tfourj_update_blocker`)

A [tinkerglass](https://github.com/tinkerglass-org/tinkerglass) mod that stops DJI's updater, so no app can install
firmware on the goggles.

For the Goggles N3 (`01.00.1500`) and Goggles 3 (`01.00.1600`). Tested on both.

![Update Blocker on the goggles](screenshots/settings.webp)

## Use

Turn on **Block firmware updates** on the mod's page. The status changes to **Updates blocked** once the
updater has been idle for 5 seconds. After an update, restart the goggles once more before it can block again. A running update is never stopped.

To update the goggles, turn the setting off and restart them first.

**Spoof reported firmware** is off by default and shown only while **Block firmware updates** is on. Reconnect the app after changing it.

**Reported version** picks what apps see, and the status shows it:

| Choice | Goggles N3 | Goggles 3 |
|---|---|---|
| Latest | `01.00.1500` | `01.00.1700` |
| Stock (installed) | `01.00.1500` | `01.00.1600` |
| Older | `01.00.0900` | `01.00.1600` |

The stock version is read from the goggles on the Goggles N3, and fixed in the mod on the Goggles 3.

With an older version apps may offer an update, which is refused. With the newest one they should not offer any. On a
Goggles N3 reporting `01.00.0900`, an update was refused with code `0xe0`.

## How it works

DJI Fly and DJI Assistant 2 send firmware to the service `dji_upgrade`. The mod stops it by setting DJI's own property
`dji.upgrade_service` to `0`. No DJI file is changed.

- DJI starts the updater at every power-on, so updates are possible until the mod has stopped it.
- Without tinkerglass running after a restart, updates are not blocked.
- While blocked, apps may not be able to read the firmware version from the goggles.
- With **Spoof reported firmware** on, the mod answers version requests in the updater's place and refuses everything else.
  The installed firmware is not changed.
- DJI Fly shows the reported version, but its manual check for updates does not finish while updates are blocked.

### DJI Fly's manual check for updates

It most likely waits for the updater to register with the app, which a stopped updater does not do. From the logs of a
Goggles 3:

| Step | Updater running | Updates blocked, version spoofed |
|---|---|---|
| DJI Fly asks for the release | Answered | Answered by the mod |
| The updater registers with DJI Fly | Yes | No |
| DJI Fly asks for the signed firmware config | Answered | Never asked |
| DJI Fly asks for the module version | Answered | Never asked |

Nothing is installed while it waits.

## Configs of other versions

DJI Assistant 2 checks DJI's signature on the config of the reported version. The goggles only have the one of the
installed version, so for another one add it yourself. Get it from the files of that update:

```sh
python3 tools/extract_config.py <folder or file of the update>
```

Then copy it to the goggles, here for the Goggles N3, and pick the version again:

```sh
adb push out/configs/zv300/01.00.0900.cfg.sig /data/tinkerglass/data/tfourj_update_blocker/
```

The script also prints the line that `src/spoof.c` needs to report a new version. The configs are DJI's files, so do not
publish them.

## Build

From a tinkerglass checkout:

```sh
pnpm tg dev pack --dir=../tinkerglass-mod-update-blocker
```

Test the rules for stopping the updater:

```sh
cc -Wall -Wextra -Isrc test/policy_test.c -o out/policy_test && out/policy_test
```

Test the version answers:

```sh
python3 test/responder_test.py
```

Test the config extraction:

```sh
python3 test/extract_config_test.py
```
