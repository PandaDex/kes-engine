---
title: Command line
description: Options the engine and the example game read from the command line.
sidebar:
  order: 3
---

Options are case-insensitive and may start with `-` or `--`. Values go after `=` or as the next argument: `-renderer=d3d11` and `-renderer d3d11` are the same.

None of these are saved to the player's settings.

| Option | |
| --- | --- |
| `-renderer=vulkan\|d3d11` | renderer backend, when the build allows choosing |
| `-windowed`, `-borderless` (or `-windowedfullscreen`), `-fullscreen` | window mode |
| `-ResX=1280 -ResY=720` | resolution |
| `-vsync`, `-novsync` | vsync |
| `-language=<code>` | language, e.g. `pl` or `pt_BR` |
| `-assetpath <path>` | content root to load assets from |
| `-map=<path>` | startup map. Read by the example game's `main.cpp`, not the engine. |

With `KES_DEBUG_TOOLS`:

| Option | |
| --- | --- |
| `-debug-crash` | crash before the window opens |
| `-debug-crash-upload` | grant crash upload consent for this run |
| `-debug-gpu-fault=<frame>` | simulate a fatal GPU error on that frame |

## Environment variables

| Variable | |
| --- | --- |
| `KES_RENDERER` | renderer backend, below the command line in priority |
| `SENTRY_DSN` | crash upload DSN for builds without `KES_CRASH_DSN` |

## Reading your own options

```cpp
#include "command_line.h"

EngineSetCommandLine(argc, argv);   // in main, before EngineStart

if (CommandLineHasFlag("skipintro"))
    skipIntro = true;

int seed = 0;
if (CommandLineGetInt("seed", seed))
    Random::Seed(seed);
```

`CommandLineGetValue`, `CommandLineGetFloat` and `CommandLineGetArguments` are also available.
