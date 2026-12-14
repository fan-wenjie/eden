# Eden Android multiprocess IPC architecture

This document describes how eden runs the emulator core in a dedicated backend
process on Android, how the two processes talk to each other, and how all
binding code is generated at build time. Section 3 covers the split present
path: on Android the backend renders into shared AHardwareBuffers and the
frontend imports them into its own Vulkan swapchain, then presents them with
`vkQueuePresentKHR`. The frontend owns a `VkDevice` and `VkSwapchainKHR`, but
never shares the backend's device. There is no build switch for this: the split
path is the only Android present path, so it is selected by `__ANDROID__`.

The architecture follows suyu's Android port (commits
`14a6e2f830`, `44d7ceb283`) and Lemon's `185b18f5d2`, but it is **re-implemented
against eden's own JNI surface**: every entry point and every Kotlin callback
that eden's `NativeLibrary`/`NativeInput`/`NativeConfig` already exposed was
enumerated and turned into a protobuf method, instead of copying suyu's Java
classes over.

## 1. Process model

Switch emulation needs ownership of a huge virtual address space
(2^38 bytes with NCE), which conflicts with the layout of a zygote-derived
Android app process. The core therefore runs in its own process:

```
┌──────────────────────────────┐      ┌───────────────────────────────┐
│ frontend (zygote app)        │      │ backend (fork + fexecve)      │
│ dev.eden.eden_emulator.debug │      │ libeden.so (renamed exe)      │
│                              │      │                               │
│ Compose UI / settings /      │◄────►│ core / video_core / audio_core│
│ input / overlay, SurfaceCtrl │      │ Binder implementation holder  │
│ Backend.kt ── socketpair ─── ├──────┤ dynarmic / NCE                │
│ FrontendDispatcher           │      │ libpreload.so (LD_PRELOAD)    │
└──────────────────────────────┘      └───────────────────────────────┘
        fd 3 (RPC) + present socket (AHB frames / sync fd / Return)
```

The bootstrap fd 3 carries RPC; the dedicated present socket (Section 3.2)
carries shared AHardwareBuffer frames, sync fds, and the returned-frame
messages. On Android the backend holds no `VkSurfaceKHR` or `VkSwapchainKHR`;
its `Device` aliases the graphics queue family as the present family so the
shared queue-creation code stays unchanged. Desktop builds keep the surface,
swapchain, and a real present queue.

- `android_jni.cpp: createBackend()` does `fork()` + `fexecve()` on the
  packaged `libeden.so`; `main.cpp` immediately sets
  `prctl(PR_SET_PDEATHSIG, SIGKILL)` so the kernel reaps the backend when the
  frontend dies.
- Android only packages `.so` files, so the backend executable is built with
  `set(CMAKE_EXECUTABLE_SUFFIX ".so")` (`jni/CMakeLists.txt`) and shipped as
  a jniLib named `libeden.so`. The JNI shim stays in the separate
  `libeden-android.so`.
- `libpreload.so` is not a link-time dependency of `libeden.so`. The frontend
  puts it in `LD_PRELOAD` before `fexecve`, so the dynamic linker maps it into
  the backend ahead of everything else and its constructor reserves the whole
  guest address space at a low fixed address. `main()` then re-opens it with
  `dlopen(RTLD_NOLOAD)`, copies the `virtual_base`/`virtual_last` exports, drops
  the handle again, and refuses to start (`return -1`) when the reservation is
  missing or invalid; the guest→host identity mapping is a startup precondition
  (Section 6).

## 2. IPC protocol

### 2.1 Single source of truth: `eden_ipc.proto`

`src/android/app/src/main/proto/eden_ipc.proto` is the only protocol
definition:

- `enum BackendMethod` (258 entries) + one `XxxRequest`/`XxxReply` pair per
  method: frontend → backend calls (the former JNI surface of
  `NativeLibrary`, `NativeInput`, `NativeConfig`, `NativePostProcessing`,
  `NativeFreedreno`, players/network/applets);
- `enum FrontendMethod` (22 entries) + per-method messages: backend →
  frontend callbacks (progress dialogs, software keyboard, overlay/controller
  registration, exit, content-URI opening, file-descriptor passing);
- shared struct messages (`GameDir`, `OverlayControlData`, `PlayerInput`,
  `Patch`, `KeyboardConfig`, `KeyboardData`) and their enums.

An empty `Reply` means a one-way call; a `Reply` with a `value` field means a
return value. Widths and fixed-size arrays that protobuf cannot express
(`u8`/`char`, `PlayerInput[10]`) are declared in the generator's override
table.

### 2.2 Frame format and channels

Framing over a socketpair (`jni/android_protocol.h`):

```
int32 header { method, size } + size bytes of protobuf payload
  method > 0  call
  method < 0  reply (negated callee method id)
  method == 0  peer closed
```

- **fd 3** is `dup2`'d from the frontend during `fork()`; it is the only
  bootstrap channel;
- **per-thread message socket**: created lazily on the backend thread's first
  send/recv; one end is passed to the frontend over fd 3 with `SCM_RIGHTS`
  (`GetThreadMessageSocket()`, `thread_local`). The frontend spawns one
  service thread per received fd (`Backend.kt: onFileDescriptorEvents`);
- **dedicated channels**: `hardwareBufferFd` (legacy bitmap frames) and
  `vibratorFd` (vibration parameters from the backend) are created in order
  at startup and serviced non-blocking on the Looper;
- **present socket**: created after those two in `main.cpp:89-92`
  (`g_present_fd`), carried over the bootstrap channel, and handed straight to
  the native pump thread instead of the Backend Looper. Frames, sync fds and
  returned-frame messages share this one socket; see Section 3.2.

### 2.3 Nested calls

If a forward (positive) call arrives while waiting for a reply, dispatch it
in place, otherwise the two processes deadlock:

- backend: `TransactFrontend()` (`jni/ipc_transport.h`) calls
  `DispatchBackendCall()` locally on a positive id, replies with the negated
  id, then keeps waiting;
- frontend: `Backend.transact()` mirrors this;
- UI-thread calls unwind through `postToMainLooper`, so the UI thread can
  still serve nested callbacks.

### 2.4 Backend → frontend callbacks

`FrontendClient::Instance().Xxx(...)` (generated `frontend_client.h`) sends the
call; `FrontendDispatcher.dispatch()` on the frontend maps the id to the
Kotlin `Frontend` implementation (`Frontend.kt`). `NativeLibrary_startMainLooper`
is the first call the backend makes; its out-parameter becomes the backend
exit code.

### 2.5 SAF `content://` URIs (the backend has no JVM)

Documents chosen by the frontend are `content://` URIs, which the backend
cannot open. `Common::FS::Android::OpenContentUri()` (`jni/fs_android.cpp`)
reverse-calls the frontend method `NativeLibrary_openContentUri` (id 12) so the
frontend opens the document with ContentResolver; the fd then comes back over
the bootstrap channel with `SCM_RIGHTS` and is installed through the backend
method `NativeLibrary_syncFileDescriptor` (id 257), after which the backend maps
it read-only (`common/fs/file.cpp: PlatformMapContentUri`).
Because a URI carries no filename, the frontend passes a synthetic extension
that doubles as the target filename (keys installation).

## 3. Present split (`__ANDROID__`)

The split build publishes frames across the process boundary: the backend
renders into shared AHardwareBuffers, the frontend imports those buffers into
its own Vulkan swapchain and presents them to the SurfaceView. This is the only
Android present path, so there is no extra build switch: the shared rendering
code is guarded by `__ANDROID__` (`video_core`), and the Android-only targets
(`libeden`, `eden-vk-present`, `eden-android`) always compile the split side in.
Desktop builds keep `VkSurfaceKHR` + `VkSwapchainKHR` + a real present queue in
the `#else` branch of the same guards.

### 3.1 Roles

- **Backend** (`libeden.so`): no `VkSurfaceKHR`, no `VkSwapchainKHR`. It
  creates its device through the ordinary selection path (`CreateDevice` with a
  null surface), renders into per-slot AHB-backed images (`RecreateFrameAhb`,
  `vk_present_manager_android.cpp`), releases them to
  `VK_QUEUE_FAMILY_FOREIGN_EXT`, and publishes a completion signal over the
  present socket. `Device::SetupFamilies()` aliases the graphics family as the
  present family on Android, so the upstream `present_family` /
  `GetPresentQueue()` / queue-create paths remain unchanged; `vk_swapchain.{h,cpp}`
  is wrapped in `#if !defined(__ANDROID__)` so `Swapchain` is not compiled at all.
- **Frontend** (`eden-android` + `eden-vk-present`): creates its own Vulkan
  instance, device and `VkSwapchainKHR` against the `SurfaceView`'s
  `ANativeWindow`. It imports each shared AHB as a `VkImage`, blits that image
  into the acquired swapchain image, and calls `vkQueuePresentKHR`.

### 3.2 Present socket protocol

The present socket is created after the bootstrap fd 3, the hardware-buffer
channel and the vibrator pipe; `main.cpp:89-92` stores it in `g_present_fd`,
`Backend.kt:187-188` receives the handle and calls `nativeStartPresent`.
Messages (`present_shared.h`):

| id | message | accompanying transferred object |
|---|---|---|
| `0x50` | `Create` | one AHardwareBuffer handle |
| `0x51` | `Frame` | one sync fd (the exported completion signal, a `sync_file`) |
| `0x52` | `Return` | none — returns `frame_id` once the slot is free |

A `Create`/`Frame` message is always followed by exactly one object on the
same socket (`present_shared.h`). The backend's `ReturnLoop`
(`present_backend.cpp:93-116`, thread started at `:157`) is the **only**
reader of this socket: `Return` messages carry the slot return in order, and a
second reader would steal frame slots.
A `Return` is sent once the frontend has completed the copy-fence wait in
`Present()` (`front_present.cpp`), so the backend can reuse the slot only after
the GPU has finished reading the AHardwareBuffer; the backend reuses a slot
when `OnFrameReturned` pushes it back onto `free_queue`
(`vk_present_manager_android.cpp`, `OnFrameReturned` / `AcquireFreeFrame`).

### 3.3 Device handshake

There is none. The frontend has its own `VkDevice`, so nothing has to be
matched: an `AHardwareBuffer` is a system handle, and the backend exports and
the frontend imports it without sharing a `VkDevice` or device UUID. The
backend picks its physical device through `Settings::values.vulkan_device` like
every other build. `Device::GetSuitability(false)` enables the Android interop
extensions (`VK_EXT_queue_family_foreign`,
`VK_ANDROID_external_memory_android_hardware_buffer`) and the present manager
then probes the `sync_file` source in upstream order — a timeline semaphore
whose completion is exported through a binary semaphore payload first, an
exportable `SYNC_FD` fence as the fallback — and stops instead of presenting
unsynchronized when neither is available.

### 3.4 Frontend Vulkan present

- The frontend creates its own instance/device/swapchain on the `SurfaceView`
  window (`front_vulkan.cpp`). AHB slots are imported with
  `vkGetAndroidHardwareBufferPropertiesANDROID`; each `Frame` triggers an
  acquire, a `vkCmdBlitImage` into the swapchain image, and
  `vkQueuePresentKHR`.
- `preTransform` is `VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR`. The blit copies
  the backend image straight across without rotating or swapping extents, so
  the Android compositor must apply `currentTransform`; claiming the image is
  pre-rotated here would rotate an already-landscape frame by 90° on devices
  whose natural orientation is portrait.
- Frame pool: 6 AHB slots, `FRONT_PRESENT_FRAME_COUNT=6`, format
  `R8G8B8A8_UNORM` (37). A new `Surface` recreates the swapchain; imported AHB
  slots stay valid because they are owned by the backend.

### 3.5 Cross-process synchronization

Every frame is completed by exactly one `sync_file`: `PublishFrame`
(`vk_present_manager_android.cpp`) finishes the release barrier of the slot
image, the drain step exports the completion as an fd and hands it to the
frontend, which polls it on the CPU before `vkQueuePresentKHR`; it is never
imported there as a `VkFence` or `VkSemaphore`.

The completion mechanism is picked once in the `PresentManager` constructor, in
the same order as upstream's `MasterSemaphore`: **timeline first, `VkFence` as
the fallback**. Whichever is picked has to be exportable as a `SYNC_FD`, so
each term is probed together with its export capability.

- **Timeline mode (preferred).** Taken when `Device::HasTimelineSemaphore()` is
  true (Vulkan 1.2 timeline semaphores; upstream also excludes the Turnip
  driver) and `VK_KHR_external_semaphore_fd` advertises
  `VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT` for
  `VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT`. `PublishFrame` then records
  the release barrier into the `Scheduler` itself and calls
  `Scheduler::Flush(slot_semaphore, frame.render_ready)`, so a single queue
  submission carries the master timeline signal and a per-slot binary semaphore
  and is ordered after the renderer's flush. Readiness is the
  master tick the flush returns (`MasterSemaphore::Refresh` + `IsFree`), and the
  fd comes from `vkGetSemaphoreFdKHR` on the slot semaphore. A timeline
  semaphore cannot be exported as a `SYNC_FD` itself — the handle type needs a
  binary payload — which is why the slot semaphore exists. Exporting moves the
  payload out of it, so `GetRenderFrame` recreates the slot semaphore before the
  next flush.
- **Fence mode (fallback).** Taken when `VK_KHR_external_fence_fd` is available
  and `vkGetPhysicalDeviceExternalFenceProperties` advertises
  `VK_EXTERNAL_FENCE_FEATURE_EXPORTABLE_BIT` for `SYNC_FD`. Each slot owns a
  `VkFence` created with `VK_EXPORT_FENCE_CREATE_INFO`; `PublishFrame` submits
  the release barrier from a private command buffer directly on the graphics
  queue with that fence, and the drain polls it with `vkGetFenceStatus`, falls
  back to a bounded `vkWaitForFences` and exports it with `vkGetFenceFdKHR`. A slot's fence is reset in `GetRenderFrame`
  if it still reports signaled, because exporting a `SYNC_FD` consumes the
  signal state on some drivers.
- **Neither.** The constructor throws `VK_ERROR_EXTENSION_NOT_PRESENT`, like a
  missing AHB extension: the backend can never hand a finished frame over, so it
  stops. Device creation stays capability-agnostic so driver-info probes still
  work; only the present path rejects a device that can never present.
- **Deferred publication.** `PendingPresent` carries `frame_id`/`frame_index`
  plus the fence handle and tick of the mode in use. Publication is deferred
  while the completion signal is not ready, within a window of
  `PRESENT_DEFERRED_FRAMES = 3`; once the window is full (or on a forced drain)
  the frame is waited for with a bounded 50×1 ms round, and a timeout returns
  the slot to the pool with an error instead of blocking forever. A frame whose
  fd could not be exported is dropped rather than published without its fd,
  because the present socket expects exactly one transferred object per `Frame`.
  The master tick is only consulted in timeline mode, where it is the authority.

On-device probe (V2505A, SM8850, Adreno 840, driver 512.842.27, Vulkan
1.4.295): fence `SYNC_FD` features `0x3` (exportable | importable,
compatibleTypes `0x8`). Two runs of the previous selection code exported
6600/6600 and 6240/6240 fences with no failure. With the transaction path the
frontend sustains 41-50 fps at 3168×1440 on the Skyrim title screen, one frame
in flight (the backend waits for the previous frame before drawing the next), so
each presented frame costs roughly one extra vsync of latency.

### 3.6 Threads and fd ownership

| side | thread | role |
|---|---|---|
| backend | `GPU` thread + `VulkanWorker` scheduler thread (`gpu_thread.cpp:31`, `vk_scheduler.cpp:271`) | records rendering into AHB slots; `PublishFrame` releases to the foreign family and flushes |
| backend | `ReturnLoop` | single reader of the present socket; dispatches `Return` (and the legacy `Identity`) |
| frontend | `Backend` HandlerThread (`Backend.kt:18`) | RPC callbacks + vibrator fd (`:96-107`) |
| frontend | per-thread RPC `Thread(threadGroup)` (`:64-71`) | one per lazily created backend thread socket |
| frontend | `VulkanPresent` + `ReceiverLoop` | receiver reads the present socket; the present thread imports AHBs, blits into the `VkSwapchainKHR` and calls `vkQueuePresentKHR` |
| frontend | present completion | polls the backend sync fd before submit, calls `vkQueuePresentKHR`, then sends `Return`; the backend `ReturnLoop` recycles the slot |

The backend closes the fence fd it handed over (`present_backend.cpp:67`); the
frontend's release thread closes its copy after the present fence signals
(`front_present.cpp:144`, `:153`). The present socket is created in `main.cpp`,
passed over the bootstrap channel, and owned by the JNI layer; `Stop()` joins
the release thread and shuts the socket down (`front_present.cpp:496`).

## 4. Build-time code generation

Editing the interface means editing `eden_ipc.proto` only; everything else is
regenerated by the build. **Nothing generated is committed.**

Chain:

1. `com.google.protobuf` plugin (`protobuf-gradle-plugin` 0.10.1) compiles
   `src/main/proto` per variant with `builtins { create("java") { option("lite") } }`
   and `generateDescriptorSet = true`. Java-lite output is registered as a
   source dir automatically; `protobuf-javalite:3.21.12` is the runtime.
2. `:app:generateIpcApi` (`EdenIpcProtoGenTask` in
   `src/android/buildSrc/src/main/kotlin/EdenIpcProtoGen.kt`) consumes the
   `descriptor_set.desc` produced by step 1 and emits:
   - `build/generated/source/proto/main/cpp/` → `binder.h`,
     `backend_dispatch.{h,cpp}`, `ipc_converters.{h,cpp}`,
     `frontend_client.h` (handed to CMake as `-DEDEN_IPC_API_GEN_DIR=<dir>`);
   - `build/generated/source/proto/main/kotlin/` → `BackendApi.kt`,
     `FrontendDispatcher.kt` (added as a `sourceSets` java/kotlin dir).
3. `configureCMake*` and `KotlinCompile` tasks both `dependsOn(generateIpcApi)`,
   so the generated sources always exist before CMake configure / Kotlin
   compile.
4. CMake `add_custom_command` runs protoc (3.21.12, resolved as a Maven
   artifact from Maven Central; override the location with
   `-DEDEN_PROTOC_EXE=`) to build `eden_ipc.pb.{h,cc}` from the
   same proto, compiled into `libeden`.

### 4.1 Is regeneration actually automatic?

Gradle's up-to-date checks are **content-hash** based, so the answer was
verified empirically rather than assumed:

| action | `generateMainlineDebugProto` | `generateIpcApi` | generated `cpp/*` timestamp |
|---|---|---|---|
| no change | UP-TO-DATE | UP-TO-DATE | unchanged |
| append a comment to the proto | reruns | **UP-TO-DATE** (descriptor bytes unchanged, so this is correct) | unchanged |
| add `message ProtoRegenProbe { int32 value = 1; }` | reruns | **reruns**, rewrites all 6 C++ + 2 Kotlin files | updated |

So: proto edits that change the descriptor set regenerate everything (C++,
Kotlin, and the `.pb.cc` via CMake); comment-only edits correctly do nothing.
This is the standard "official protobuf plugin + custom task consuming the
descriptor set" wiring that Google documents for Android
(`protobuf-gradle-plugin`, `generateProtoTasks { all().each { builtins { java { option 'lite' } } } }`
plus `generateDescriptorSet`).

## 5. Frontend → backend

Every former JNI entry point is an RPC:

```
Kotlin Backend.stub.NativeLibrary_xxx(...)
  → Backend.transact() ──socketpair──► JNI (two universal signatures: (I[I)[B / (II[B)V)
  → TransactBackend → backend_dispatch.cpp → Binder::Instance() implementation
```

The JNI surface collapses to two functions (`nativeSendMessage` /
`nativeRecvMessage`), so adding an IPC method needs no JNI change at all.

## 6. Identity mapping: guest address == host address

Android has no offset between guest and host addresses; the guest2host
base is structurally zero (ported from Lemon `df30ba08e2`, verified on device):

- `libpreload` reserves the entire guest address space at a low fixed address
  with `mmap(MAP_FIXED_NOREPLACE)` and exports `virtual_base`/`virtual_last`;
- the frontend sets `LD_PRELOAD` on the child environment before `fork()` +
  `fexecve`, and `main()` re-opens the library with `RTLD_NOLOAD` to read those
  two exports, which doubles as proof that the preload really happened. The
  values are copied into globals declared in the global module fragment of
  `host_memory.cpp`, then the handle is closed again;
- there is no weak-symbol probe and no fallback path: a backend whose preload is
  missing, unloaded or out of range refuses to start. On Android the arena is
  always fixed-mapped, `Map/Unmap/Protect` treat `virtual_offset` as an absolute
  address (`mmap(MAP_FIXED)`), `Release()` does not `munmap` and
  `EnableDirectMappedAddress()` is a no-op (the arena must keep the reservation
  until process exit);
- `core/memory.cpp` on Android stops tracking the arena through the page
  tables: `MapMemoryRegion`/`UnmapRegion`/`ProtectRegion` go straight to the
  host buffer.

Failure modes seen while validating this:

- the DRAM backing file must be `ftruncate`d to its full size even when
  `ASharedMemory_create` was used — otherwise the first guest DRAM write
  raises `SIGBUS BUS_ADRERR` during kernel init;
- the backend process has no JVM: `GetEnvForThread()` must return null (and
  `RunJNIOnFiber` return a default value) instead of dereferencing the
  (null) `JavaVM` captured in the frontend.

## 7. Known degradations in this port

These entry points exist so the frontend compiles and runs, but are currently
stubs or simplified:

- `registerController` is a no-op (`NativeInput.kt`); the
  `NativeInput_getAxesOfController` / `getKeysOfController` /
  `getPropertyOfControllers` callbacks return empty collections (`Frontend.kt`);
- `surfaceChanged` uses `resources.displayMetrics` instead of the real
  `SurfaceHolder` size;
- `supportsFrameGeneration` returns false (`native_extra.cpp:80-83`), so the
  frontend falls back to no frame generation. In the split build this is a
  hard limitation, not a stub: shared AHBs carry
  `GPU_FRAMEBUFFER | GPU_SAMPLED_IMAGE` only (`vk_present_manager_android.cpp`),
  with no `STORAGE` usage, and `storage_supported`/`storage_capable` are forced false
  in the frame-creation paths, so `NeedsStorage` never hands out a storage image
  (`:363-365`). LSFG cannot run over these buffers;
- `UpdateFrameRateHint` is a no-op in the split build. The backend
  `EmuWindow` never receives a surface (`render_surface` stays null,
  `emu_window.cpp:31`), so the hint routine returns early
  (`emu_window.cpp:177-181`); the frontend does not set a frame-rate hint on
  its swapchain.
- `openContentUri` depends on the added `NativeLibrary_syncFileDescriptor`
  fd-passing method.

## 8. File index

| Path | Role |
|---|---|
| `src/android/app/src/main/proto/eden_ipc.proto` | single source of the protocol |
| `src/android/buildSrc/src/main/kotlin/EdenIpcProtoGen.kt` | code generator (Kotlin/JVM, runs inside Gradle) |
| `src/android/app/build.gradle.kts` | protobuf plugin wiring + `generateIpcApi` |
| `src/android/app/src/main/jni/main.cpp` | backend process entry + `g_present_fd` setup |
| `src/android/app/src/main/jni/android_protocol.h` | frame protocol + `SCM_RIGHTS` |
| `src/android/app/src/main/jni/ipc_transport.h` | `TransactFrontend` + nested dispatch |
| `src/android/app/src/main/jni/android_jni.cpp` | JNI shim + `fork`/`fexecve` + present entry points |
| `src/android/app/src/main/jni/present/present_backend.{h,cpp}` | backend present half: `ReturnLoop`, frame-ready hooks, fd passing (the old identity handshake survives only as a legacy message) |
| `src/android/app/src/main/jni/present/front_present.{h,cpp}` | frontend present: AHB import, Vulkan swapchain blit, `vkQueuePresentKHR`, slot return |
| `src/video_core/renderer_vulkan/present/present_shared.h` | split constants, payloads, hooks |
| `src/video_core/renderer_vulkan/vk_present_manager_android.cpp` | Android `PresentManager`: AHB frames, sync-source selection, slot return |
| `src/video_core/renderer_vulkan/vk_present_manager_platform.h` | compile-time selection of the platform `PresentManager` header |
| `src/video_core/renderer_vulkan/renderer_vulkan.cpp` | device creation for the split build (null surface; no per-frontend UUID match) |
| `src/preload/preload.cpp` | fixed reservation of the guest address space |
| `src/android/app/src/main/java/org/yuzu/yuzu_emu/Backend.kt` | channel management + serve/transact loops |
| `src/android/app/src/main/java/org/yuzu/yuzu_emu/Frontend.kt` | frontend callback implementations |
| `src/common/host_memory.cpp`, `src/core/memory.cpp` | identity mapping |
