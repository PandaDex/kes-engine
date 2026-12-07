---
title: Crash reporting
description: Crashpad minidumps, optional uploads with player consent, GPU failures and reading a dump.
sidebar:
  order: 19
---

Crashes are captured with [sentry-native](https://github.com/getsentry/sentry-native) and its Crashpad backend. `crashpad_handler` runs as a separate process, so stack overflows and heap corruption still produce a minidump. It starts in `EngineStart`; games need no code for it.

It works without a server. By default dumps stay on the player's machine and nothing is uploaded.

## On a crash

- A minidump is written to `<user data>/crashes/reports/`.
- The run's log is saved under `<user data>/crashes/attachments/`.
- The next run logs `The previous run crashed.` Check it with `CrashReporterCrashedLastRun()`, for example to ask the player to send the report.

Every report carries the release (`<name>@<version>+<commit>`), the build configuration, and `renderer` and `map` tags.

## Uploading

Uploads need both:

1. A DSN at configure time: `-DKES_CRASH_DSN=https://<key>@<host>/<project>`. Any Sentry-compatible server works, sentry.io or self-hosted.
2. The player's consent, the `bCrashReportUpload` setting. It's off by default, so the game has to ask:

```cpp
GameSettings& settings = EngineGetGameSettings(app);
settings.SetCrashReportUploadEnabled(true);
settings.SaveSettings();
```

Treat this as a real privacy choice. An uploaded report contains:

- the crashed process's stacks and some of its memory, which can include anything the game held, the pak key included
- the run's log, which has file paths and so usually the player's user name

The `SENTRY_DSN` environment variable sets a DSN without rebuilding, for builds made without `KES_CRASH_DSN`.

## GPU failures

A lost device, a failed submit or a lost surface ends the game: the engine logs the reason, sends a fatal event (under the same upload rules), shows the player a message and exits with code 1. It doesn't try to recover. On Linux the fatal event is only logged; crash dumps still upload.

## Reading a dump

Packaging writes `<name>-<platform>-symbols-<version>.zip`. You need the one from the exact build that crashed.

Windows: unzip the symbols next to the dump and open the `.dmp` in Visual Studio (Debug with Native Only), or:

```sh
cdb -z crash.dmp -y <symbols folder> -c ".ecxr; kc; q"
```

Linux: the zip has `<exe>.debug`. Use `minidump_stackwalk`.

For uploaded reports, send the symbols to the server: `sentry-cli debug-files upload <symbols folder>`.

## Testing

`kes_crash_smoke` runs under `ctest`: it crashes a child process and checks for the dump and the next-run detection. Builds with debug tools also take `-debug-crash`, `-debug-crash-upload` and `-debug-gpu-fault=<frame>` (see [Debugging](debugging.md#debug-command-line-flags)).

## Build notes

- `KES_CRASH_REPORTER=OFF` removes it. The API stays and does nothing.
- `KES_SANITIZE` turns it off, because ASan needs the crash signals.
- Linux needs the libcurl and zlib development packages to build it. Players without libcurl still get dumps, just no uploads.
- `crashpad_handler` (and `crashpad_wer.dll` on Windows) must sit next to the executable. `kes_add_game` and `kes_package` put them there. If the handler is missing, the game logs it and runs without crash reporting.
