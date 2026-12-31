# Update Blocker (`tfourj_update_blocker`)

A [tinkerglass](https://github.com/tinkerglass-org/tinkerglass) mod that stops DJI's updater, so no app can install
firmware on the goggles.

For the Goggles N3 (`01.00.1500`) and Goggles 3 (`01.00.1600`). Tested on both.

![Update Blocker on the goggles](screenshots/settings.webp)

## Use

Turn on **Block firmware updates** on the mod's page. The status changes to **Updates blocked** once the
updater has been idle for 5 seconds. After an update, restart the goggles once more before it can block again. A running update is never stopped.

To update the goggles, turn the setting off and restart them first.

**Spoof reported firmware** is on by default, reports the latest version and is shown only while
**Block firmware updates** is on. Reconnect the app after changing it.

**Reported version** picks what apps see, and the status shows it:

| Choice | Goggles N3 | Goggles 3 |
|---|---|---|
| Latest | `01.00.1500` | `01.00.1700` |
| Stock (installed) | `01.00.1500` | `01.00.1600` |
| Older | `01.00.0900` | `01.00.1600` |
| SD card | From your file | From your file |

The stock version is read from the goggles on the Goggles N3, and fixed in the mod on the Goggles 3.

With an older version apps may offer an update, which is refused. With the newest one they should not offer any. With
the older version both apps offered an update on a Goggles N3 and a Goggles 3, and it failed to start.

### Version from the SD card

To report a version that the mod doesn't have:

1. Get DJI's config with `tools/extract_config.py`, see [Add a version](#add-a-version).
2. Save it as `update-blocker.cfg.sig` in the top folder of the SD card.
3. Set **Reported version** to **SD card**.

The mod keeps a copy, so the card can be removed. It reports the latest version if the file is missing, damaged or for
other goggles, and the status says so. Don't edit the file: Assistant checks its signature.

## How it works

DJI Fly and DJI Assistant 2 send firmware to the service `dji_upgrade`. The mod stops it by setting DJI's own property
`dji.upgrade_service` to `0`. No DJI file is changed.

- DJI starts the updater at every power-on, so updates are possible until the mod has stopped it.
- Without tinkerglass running after a restart, updates are not blocked.
- While blocked, apps may not be able to read the firmware version from the goggles.
- With **Spoof reported firmware** on, the mod answers version requests in the updater's place and refuses everything else.
  The installed firmware is not changed.

### What the apps need

DJI Fly and Assistant only finish their check once the updater has registered with them. While it is stopped, the mod
does what it would do:

| Step | Answer |
|---|---|
| Registration, every second | The mod sends it to both apps |
| Release and module version | The reported ones |
| Signed firmware config | DJI's own file of the reported version |
| List of the installed modules | The one on the goggles, with the reported version in it |
| Start of an update | Refused |

Assistant checks DJI's signature on the config, so the mod has the unchanged files in `assets/`.

## Add a version

Get the config from the files of the update:

```sh
python3 tools/extract_config.py <folder or file of the update>
```

It saves it to `assets/` and prints the line for the table in `src/spoof.c`.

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

Test the config extraction and the configs in `assets/`:

```sh
python3 test/extract_config_test.py
```
