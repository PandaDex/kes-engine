---
title: Profiling
description: Capture CPU and GPU timings with Tracy, and add your own zones.
sidebar:
  order: 18
---

The engine is instrumented with [Tracy](https://github.com/wolfpld/tracy). Profiling is off by default, and with it off every profiler macro compiles to nothing.

## Build

```sh
cmake --preset x64-profile
# or
cmake -S . -B out/build/profile -DKES_PROFILING=ON
cmake --build out/build/profile --config RelWithDebInfo --target game
```

The Build Launcher's **Profiling** profile does the same. Profile optimized builds: Debug timings don't match what players get.

| Option | Default | |
| --- | --- | --- |
| `KES_PROFILING` | OFF | master switch |
| `KES_PROFILE_<CATEGORY>` | ON | zones for one subsystem |
| `KES_PROFILER_ON_DEMAND` | OFF | collect only while the viewer is connected |

| Category | Covers |
| --- | --- |
| `CORE` | `EngineTick`, startup, shutdown, frame limiter |
| `INPUT` | event pump, action evaluation |
| `WINDOW` | window events, mode changes, cursor |
| `RENDER` | renderer CPU work: draw lists, recording, resource creation, fence waits, present |
| `GPU` | GPU timestamps, shown in Tracy's GPU lane |
| `WORLD` | world update, fixed steps, map loads, animation |
| `ENTITIES` | one zone per entity per update, named after its class |
| `PHYSICS` | collision queries and steps |
| `ASSETS` | asset loads, tagged with the path |
| `AUDIO` | audio update and mixing |
| `IO` | pak mounts, file reads, log writes |
| `UI` | RmlUi events, layout, drawing |

`ENTITIES` adds a zone for every entity every frame. Turn it off (`-DKES_PROFILE_ENTITIES=OFF`) for maps with thousands of entities.

## Capture

1. Run the profiling build.
2. Start the Tracy viewer. A matching build comes with the external binaries; a viewer of another version can't connect.
3. Connect to `127.0.0.1`. The game only listens on localhost.

Without on-demand mode, data is buffered from launch, so startup and the first map load are in the capture even if you connect later.

Besides zones you get plots (frame time, events per frame, fixed steps per frame, draw counts) and every log line on the timeline.

## Reading a capture

- **`Present`, `vkAcquireNextImageKHR` or `Wait for GPU` are long**: the CPU is waiting for the GPU or vsync. Check the GPU lane, and turn vsync off to tell them apart.
- **`Fixed update loop` runs several steps a frame**: frames take longer than the fixed step, which makes the next frame slower too.
- **`(cache miss)` zones during gameplay**: a resource is created on first use. These are hitches.
- **`Log write` every frame**: something logs every frame.

## Your own zones

```cpp
#include "profiler.h"

void Spawner::Update(float dt)
{
    KES_ZONE_FN(WORLD);                             // named after the function
    {
        KES_ZONE(PHYSICS, "Find spawn points");     // name must be a string literal
        KES_ZONE_TEXTF(PHYSICS, "%d candidates", n);
        KES_ZONE_VALUE(PHYSICS, n);
        // ...
    }
    KES_PROFILE_PLOT("Spawned", static_cast<int64_t>(spawned));
}
```

One `KES_ZONE` per C++ scope; open a `{ }` block for the next. The first argument is a bare category name.

Also available: `KES_PROFILE_MESSAGE(text, length)`, `KES_PROFILE_MESSAGE_L("literal")`, `KES_PROFILE_THREAD_NAME("name")`, `KES_PROFILE_IS_CONNECTED()`. The engine already calls `KES_PROFILE_FRAME()` once per tick.

:::caution
Tracy listens on a network port while the game runs. Never ship a build with `KES_PROFILING=ON`.
:::
