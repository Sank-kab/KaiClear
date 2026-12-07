# KaiClear

Minimal, standalone Switch 2 homebrew utility (`.nro`) for inspecting, backing up, and clearing Horizon OS error reports (`erpt`) under **[kaiHEN](https://github.com/ouncebrew/kaihen)**.

---

## What KaiClear Does

Under `kaiHEN`, Horizon OS's stock `erpt` service continues writing crash and system error reports to its system save whenever an application or homebrew faults (see `ouncebrew/kaihen#38`).

**KaiClear** connects to Horizon OS's official **`erpt:r`** service (`IManager`) through `kaiHEN`'s service manager session (`henGetServiceManager`) and lets you:

- **Inspect** all stored `erpt` reports (`All`, `Crashes`, `System`), decoding each report's MessagePack payload on-device (`ErrorCode`, `CrashReportFlag`, `AbortFlag`, `ProgramId`, `RunningApplicationTitle` / `ThreadName`, timestamp, payload size, attachment count, and `SENT` / `UNSENT` status).
- **Back up to microSD** (`sdmc:/kaiclear/backups/`) before removal — enabled by default (`SD Backup: ON`), saving both the `.msgpack` report and all associated attachments (`syslog.bin.lz4`, `nxdmp.gz`, etc.).
- **Clean safely** via the official `IManager::DeleteReport` IPC command (`cmd=3`), which atomically deletes each selected report along with its attachments and commits the `erpt` journal.

---

## Important Safety Notes & Limitations

Please read carefully before using:

- **Not a ban-protection guarantee:** Removing `erpt` error reports only clears crash/error logs queued in `erpt`. It does **not** remove play logs (`pdm`), launch history, account data, or any other Horizon OS telemetry. Never assume that clearing `erpt` makes it safe to take a modified console online.
- **No raw NAND writes:** KaiClear never modifies raw NAND partitions, system calibration data, or files on disk directly. It only calls Horizon OS's own `erpt:r` IPC interface (`GetReportList`, `OpenReport`, `GetAttachmentList`, `OpenAttachment`, and `DeleteReport`).
- **Report chain note:** Horizon OS error reports include a `PrevReportIdentifier` field linking each report to the previous one. Clearing an entire category or all unsent reports is cleaner than deleting isolated older entries in the middle of the queue.
- **Beta software:** Tested on Switch 2 firmware `23.0.1` with `kaiHEN` (Protocol 14). Keep **SD Backup: ON** if you want local copies before deleting.

---

## Installation & Usage

1. Copy **`kaiclear.nro`** to `SD:/switch/kaiclear.nro`.
2. Launch **KaiClear** from `hbmenu` under `kaiHEN`.

### Controls

| Button | Action |
| :--- | :--- |
| **`Up` / `Down`** | Select report |
| **`Left` / `Right`** (or **`R`**) | Switch tab (`All` / `Crashes` / `System`) |
| **`A`** | Delete selected report (with confirmation) |
| **`X`** | Clean all reports in the current tab (`Clean All` / `Clean Crashes` / `Clean System`, with confirmation) |
| **`L`** | Toggle automatic backup to `SD:/kaiclear/backups/` (`ON` / `OFF`) |
| **`Y`** | Refresh report list |
| **`+`** | Exit to `hbmenu` |

---

## Building from Source

Requires the **`ounce-devkit`** Switch 2 toolchain (`libounce` + `libkaihen`):

```bash
make clean && make
```

Produces `kaiclear.nro`.

---

## Credits & License

- Built on **[kaiHEN](https://github.com/ouncebrew/kaihen)** (`libkaihen` Protocol 14) and **[libounce](https://github.com/ouncebrew/libounce)**.
- Horizon OS `erpt` IPC protocol reference from **[Atmosphère](https://github.com/Atmosphere-NX/Atmosphere)**.
- Licensed under **GPL-2.0-only** (see [LICENSE](LICENSE)).
