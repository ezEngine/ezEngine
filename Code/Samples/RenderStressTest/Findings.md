# Render Extraction: CPU Benchmark Findings

As of 2026-12-02, branch `user/jk/benchmark-plus-fixes`.

## Summary

Render data extraction was the CPU bottleneck in a 100k-object stress test. A series of fixes cut the Shipping frame time from 77 ms to 21 ms for static scenes and from 84 ms to 22 ms for fully dynamic ones. Cheaper draw calls cut the case with 32k unique materials from 111 ms to 75 ms. Static scenes are now GPU bound. What remains on the CPU is mostly architectural and needs a team decision.

| Case                         | Before, Dev | Before, Shipping | Now, Dev | Now, Shipping |
| ---------------------------- | ----------: | ---------------: | -------: | ------------: |
| rest100k (static)            |        72.8 |             77.3 |     20.7 |          20.7 |
| bob1k100k (1k moving)        |        74.6 |             74.8 |     20.7 |          20.7 |
| bobAll100k (all moving)      |        83.3 |             83.7 |     24.1 |          21.9 |
| unique32k (unique materials) |       145.0 |            111.3 |     97.6 |          74.7 |

CPU frame time in ms, median of 3 runs, i5-13600K with RTX 3060, Vulkan. The GPU passes (depth prepass, forward, shadows) add up to about 20 ms, which is now the limit for the static cases.

The unique32k "Now" numbers were measured in a later session than the other numbers, with shorter runs (Shipping: 3 runs of 150 frames after 40 warm-up frames; Dev: mean of 4 runs of 100 frames).

Results vary by up to 10% between sessions: before the per-draw fixes, unique32k took 98.6 ms in Shipping in one session and 107-112 ms in a later one with the same rendering code, and the GPU bound static cases moved from 20.0 to 20.7 ms. A/B runs within one session confirmed that the code changes did not cause this. During the later session the PC was in use, so the benchmark window didn't have focus. Windows gives background processes less CPU time and on hybrid CPUs may move them to efficiency cores. `RunBenchmark.ps1` raises the priority of its runs, but for reliable numbers the PC should not be used while the benchmark runs. Compare numbers only within one session.

- **Static scenes** were slow because the static render data cache fills at only 32 objects per view per frame.
- **Dynamic scenes** were slow mainly because parallel extraction tasks contend on shared memory: a global frame allocator mutex, the instance data mutex, an atomic read that was implemented as a locked write, and the reference counts of shared meshes and materials, which every render data changed through its resource handles.
- **The biggest remaining cost** is that every view repeats all per-object work.

## Comparison with Other Engines

The image this benchmark came with lists CPU frame times for ezEngine before these fixes, next to another engine ("Ours", the sample's author's engine, in two modes) and Godot 4, all on another machine. Its ezEngine numbers are consistently 1.46-1.49× our Shipping numbers before the fixes, so that machine is about 1.47× slower on this workload, and their numbers were most likely measured in Shipping. Scaling our current Shipping numbers by each case's factor estimates where ezEngine would stand on that machine now.

| Case       | Ours, mesh scene | Ours, items | Godot 4 | ezEngine before | ezEngine now (estimate) |
| ---------- | ---------------: | ----------: | ------: | --------------: | ----------------------: |
| rest100k   |             16.8 |        35.0 |    17.3 |           113.0 |              ~36 (GPU) |
| bob1k100k  |             16.7 |        35.1 |    18.2 |           110.3 |              ~36 (GPU) |
| bobAll100k |             35.5 |        45.3 |   104.1 |           123.4 |                     ~32 |
| unique32k  |            676.6 |        49.6 |    38.3 |           165.6 |                    ~111 |

CPU frame time in ms on their machine. The estimates use these factors (their ezEngine time / our Shipping time before the fixes): rest100k 1.46, bob1k100k 1.47, bobAll100k 1.47, unique32k 1.49.

- **rest100k and bob1k100k:** scaled by the CPU factor they would be about 30 ms, but on their machine ezEngine's GPU passes add up to about 36 ms (depth prepass 10.2, forward 17.1, shadows 9.1), so the GPU becomes the limit there as it is on ours. That is about 2× Godot and the other engine's mesh scene, and on par with its items mode.
- **bobAll100k:** about 32 ms, a bit ahead of the other engine's mesh scene (36 ms), ahead of its items mode (45 ms) and far ahead of Godot (104 ms). The remaining architectural finding (every view repeats all per-object work) is about this case.
- **unique32k:** about 111 ms, still far behind Godot (38 ms) and the other engine's items mode (50 ms). It is bound by per-draw CPU cost on the render side (finding 6).

The rendering settings of the other engines are not known. The sample's comments say it matches them with 4x MSAA and no SSAO, but nothing is known about their shadows (cascades, resolution, filtering) or shading. ezEngine may simply render at higher quality in this scene, so the GPU bound cases in particular don't compare like for like.

The estimates assume that the fixes scale the same way on their machine. The GPU part is the least certain: their GPU passes are about 1.8× ours, and how the frame splits between CPU and GPU there is not measured.

## Benchmark Setup

The numbers come from this sample (contributed by jayrulez), measured with `RunBenchmark.ps1` next to this file. The scene is a flat square of spheres, each a game object with an `ezMeshComponent`, all visible at once, with one shared material, a sun with 4 shadow cascades, 4x MSAA and V-Sync off.

| Case       | Command line                           | What it stresses                            |
| ---------- | -------------------------------------- | ------------------------------------------- |
| rest100k   | `-spheres 100000`                      | static objects, render data cache           |
| bob1k100k  | `-spheres 100000 -bob -bob-count 1000` | a few moving objects among many static ones |
| bobAll100k | `-spheres 100000 -bob`                 | the dynamic extraction path                 |
| unique32k  | `-spheres 32000 -unique`               | one material per object, no instancing      |

To reproduce, from the repository root:

```
pwsh Code/Samples/RenderStressTest/RunBenchmark.ps1 -Config Dev,Shipping -Runs 3
```

The script generates its own CMake workspace (`Workspace/benchmark`), builds the sample and the plugins it loads at runtime, transforms the project's assets, runs each case and writes `results.md`, `results.csv` and the raw profiler output of each run.

- **Dev vs. Shipping:** before the fixes, Dev and Shipping took the same time in the 100k cases, so Dev with its profiling scopes is the configuration to investigate in. Now that extraction is faster, Dev's extra work shows: bobAll100k takes 27.7 ms in Dev and 24.7 ms in Shipping. Compare final numbers in Shipping, which only reports the CPU frame time.
- **First run after a build:** it is much slower (unique32k took 307 ms instead of 137 ms), so the script does one unmeasured warm-up run per configuration.
- **Quick checks:** `-Warmup 40 -Frames 100` shortens a run. Use the defaults for final numbers.
- **Timeouts:** a run that takes longer than `-TimeoutSeconds` (default 300) is killed and reported.
- **GPU frame:** the GPU `RENDER FRAME` scope includes time the GPU waits for the CPU, so it follows the CPU frame time and is not a GPU cost.

## Fixes on the Branch

One commit per change, after the commits with the sample, the instrumentation, the benchmark script and this document. Each commit message explains why, what, the effect and what to discuss. Commits marked EXPERIMENT are there to measure or to show a finding and are not meant for `dev` as they are.

The effects were measured when the changes were made, in a different order than the commits are in now, so they don't add up and depend on what was already fixed at the time. At the end of the branch, RendererTest, GameEngineTest and CoreTest pass in Dev.

|  # | Commit                                                                        | Effect                                                           |
| -: | ----------------------------------------------------------------------------- | ---------------------------------------------------------------- |
|  1 | Dev builds use /Ob2                                                           | `ezResourceLock` 17 → 11 ns, bobAll100k 51.2 → 48.4 ms (Dev)     |
|  2 | ezAtomicUtils::Read uses a plain load on x86                                  | `ezResourceLock` 109 → 9 ns with two threads                     |
|  3 | ezAtomicInteger is implemented with std::atomic                               | correct and contention free on every platform                    |
|  4 | Resource acquire only writes m_LastAcquire when it changes                    | less cache line traffic on shared resources                      |
|  5 | ezCamera has no coordinate system provider for the identity mapping           | bobAll100k 45.1 → 42.2 ms, unique32k 106.9 → 101.2 ms (Shipping) |
|  6 | ezSorting::QuickSort partitions from both ends                                | sort 7.7 → 4.9 ms per view                                       |
|  7 | Per-thread frame allocators for render data                                   | contended allocation 294 → 89 ns                                 |
|  8 | Per-thread frame allocators don't lock                                        | about 0.3 ms in bobAll100k (Shipping)                            |
|  9 | Mesh extraction takes the material handle by reference                        | one refcount inc/dec less per object                             |
| 10 | Mesh render data borrows its resource handles and needs no destructor         | bobAll100k 42.2 → 26.2 ms (Shipping)                             |
| 11 | All render data with resource handles borrows them                            | (not part of the benchmark)                                      |
| 12 | Instance data fast path for existing allocations                              | 11.6 → 2.6 ms per 100k objects                                   |
| 13 | Lock-free MapFirstElementsForWriting for existing allocations                 | bobAll100k 24.3 → 22.0 ms (Shipping)                             |
| 14 | Instance data is only filled once per frame                                   | half the writes, lock wait 16 → 3 ms (instrumented)              |
| 15 | Render data sorting doesn't read the render data for ties                     | sort 8.3 → 7.7 ms per view                                       |
| 16 | Radix sort for large render data lists                                        | sort 4.9 → 2.7 ms per view (dynamic)                             |
| 17 | Cheaper render data batching                                                  | batch 2.15 → 1.50 ms per view (dynamic)                          |
| 18 | EXPERIMENT: raise the render data cache fill limit from 32 to 32768 per frame | rest100k 72.8 → 20.1 ms (Dev)                                    |
| 19 | BindMeshBuffer doesn't rebuild the vertex declaration for a new data offset   | unique32k 120.5 → 109.7 ms (Dev)                                 |
| 20 | ezMaterialManager looks up material data in a hash table                      | unique32k 110.8 → 97.6 ms (Dev)                                  |

8, 11, 13 and 16 build on other commits: 8 on 7, 11 on 10, 13 on 12, and 16 on 7 and 15. 3 costs time in Dev without 1.

Not verified:

- The branch was only built on Windows with MSVC, and EditorTest was not run.
- 10 and 11 rely on someone else keeping the borrowed resources alive. This was not checked for every render data type. The case to look at is cached static render data after a mesh reload drops a default material, or after a tree reload drops a Kraut LOD mesh.
- 14 requires that instance data doesn't depend on the view. Only checked for the sky box and Kraut.

The atomic read fix probably matters well beyond rendering. Every `ezAtomicInteger` read in the engine took exclusive ownership of its cache line, so threads that only read the same value slowed each other down. A separate commit implements `ezAtomicInteger` with `std::atomic`, which fixes this on every platform; the free `ezAtomicUtils` functions keep the x86-only fix, see Next Steps.

## Findings for Discussion

Numbered in the order they were found, not by importance. For the dynamic case, the largest remaining costs are findings 10 (one thread per view) and 2 (every view repeats the per-object work), then sorting (3) and batching (11). Findings marked "fixed" or "prototype" are on the branch.

### 1. Render data owned reference-counted resource handles (prototype on the branch)

Each `ezMeshRenderData` copied a mesh handle and a material handle, and `Fill()` took both by value. Every copy changes the resource's reference count, and all extraction threads write that same counter. Because of the handles, render data also had a destructor, so the frame allocator recorded every allocation in a hash table to destroy it at the end of the frame.

| Step (from `-microbench`)                   | 1 thread | 2 threads at once |
| ------------------------------------------- | -------: | ----------------: |
| Allocate `ezMeshRenderData` (has destructor) |    70 ns |             80 ns |
| Allocate a POD of the same size             |    30 ns |             35 ns |
| Copy and destroy one resource handle        |    10 ns |             39 ns |

With two views, creating the render data cost about 3× as much as with one (25.7 ms vs. 8.5 ms for 100k objects per view, instrumented).

The prototype adds `ezBorrowedResourceHandle<T>`, a generic POD handle that references a resource without changing its reference count. `ezMeshRenderData` stores borrowed handles; the component keeps the owning ones, and resources are destroyed only well after their last owning handle is gone. Turning the handle into a resource pointer still happens at render time through `ezResourceLock`, so loading fallbacks work as before, also for cached static render data.

Borrowed handles alone don't remove the destructor: `ezRenderData` derives from `ezReflectedClass`, whose virtual destructor makes every render data non-POD. `ezRenderDataNeedsDestructor<T>` lets a render data type declare that its destructor does nothing; `ezMeshRenderData` does, so it is allocated without a destructor function. All other render data types with resource handles (custom meshes, skinned meshes, sprites, lens flares, quad and trail particles, terrain, gizmos) do the same.

Result: bobAll100k 42.2 → 26.2 ms in Shipping, about twice the gain the microbenchmarks suggested.

### 2. Every view repeats all per-object work

The main view and the shadow view each send `ezMsgExtractRenderData` to every object, create their own render data, take two resource locks and write the instance data offset. They do this in parallel, on the same objects in the same order, so every component write (instance data offset, frame stamp) moves that component's memory back and forth between the cores. The second view therefore costs more than the first one alone.

The per-object work (transform, instance data, render data with its sorting key) could run once per frame, with views only culling and referring to the results. This would also make the number of shadow cascades much cheaper.

### 3. Sorting render data (fixed on the branch)

`ezSorting::QuickSort` was about 1.7× slower than `std::sort` on render data: 7.7 ms against 4.6 ms per view for 100k render data. It used a Lomuto partition (a swap for every element smaller than the pivot) and recursed into both halves. On random keys both were equally fast, so the gap came from the partly sorted order the render data arrives in.

- `ezSorting::QuickSort` now uses a median-of-three pivot and a partition that scans from both ends, and recurses only into the smaller part. 7.7 → 4.9 ms per view, close to `std::sort`. This affects every `Sort()` in ez.
- Lists of 512 or more render data are sorted with an LSD radix sort over (sorting key, owner ID), skipping byte positions where all elements are equal. 4.9 → 2.7 ms per view for dynamic objects, 4.9 → 2.0 ms for static ones. The cvar `Rendering.RadixSort` switches back for comparisons.

The whole list is still sorted from scratch every frame per view, even though the order barely changes between frames.

### 4. Two resource locks per object, every frame (measured, not worth it for now)

Mesh extraction locks the mesh to get its submesh list and the material to get its render data category. After the atomic fix this costs about 10 ns each. Both values rarely change and could be cached in the component, invalidated with the resource change counter.

To find the upper bound of that gain, an experiment acquired both resources with `PointerOnly`, which skips all loading logic (only valid because everything in the scene is loaded). With one view and 100k dynamic objects, extraction went from 11.7 to 10.7 ms. A real cache would save less, since it still has to detect reloads and loading fallbacks, and it has to be safe when several views extract the same component in parallel. The experiment was not kept.

### 5. The static render data cache fills too slowly

Only 32 static objects per view are added to the cache per frame (`MaxNumNewCacheEntries`, unchanged since 2018). 100k static objects need about 3000 frames until extraction uses the cache. The EXPERIMENT commit raises the limit to 32768, which preallocates that many entries per view. A real fix needs a growable list or a time budget.

### 6. unique32k is limited by the cost per draw call (partly fixed on the branch)

Extraction takes 9 ms. The scene has 32k objects, but all views and passes together draw about 104k batches per frame, each with its own material.

Two causes are fixed:

- `BindMeshBuffer` never recognized that an instanced batch uses the same mesh as the previous one, because the stored vertex attributes include the appended data offsets attribute. Every batch rebuilt the vertex declaration and rebound the pipeline.
- The material data was looked up in an `ezMap`, twice per draw.

What remains, per frame in Dev. The numbers include the cost of the timers, so use them to compare steps:

| Step                                                                   | Time (ms) | Per draw (ns) |
| ---------------------------------------------------------------------- | --------: | ------------: |
| `ezMeshRenderer::RenderBatch`, total                                   |     105.9 |          1014 |
| Before the draw: mesh lock, binding buffers, permutation variables     |      27.4 |           262 |
| `ApplyContextStates`, total                                            |      51.2 |           490 |
| ↳ `ApplyMaterialState`: material lock, data lookup, permutation variables |   20.1 |           192 |
| ↳ Bind groups (lookup or creation 9.3, `SetBindGroup` 2.7)             |      14.6 |           140 |
| ↳ `UploadConstants`                                                    |       7.7 |            73 |
| ↳ Rest, including an `ezLogBlock` per draw                             |       8.8 |            84 |
| Encoder draw call, including Vulkan                                    |      20.2 |           194 |

The cost is now spread out. Smaller candidates:

- `UploadConstants` binds the global constant buffer by name and locks a global mutex for every draw.
- Permutation variables are set by name for every batch, also when they don't change.

Larger options are recording command buffers on several threads, or storing all materials of a shader in one buffer with an index per instance, so that objects with different materials can share an instanced draw call (`MaterialManager.h` has a TODO about the single buffer; materials with different textures would also need bindless textures).

### 7. Dev builds didn't inline standard library helpers (fixed on the branch)

Dev compiled with CMake's RelWithDebInfo flags, `/O2 /Ob1`, which only inline functions marked `inline`. MSVC's `std::atomic` calls the helper template `std::_Atomic_address_as`, which is not marked `inline`, so in Dev every `std::atomic` operation was a real function call: more than 900 call sites in `ezCore.dll` alone. After `ezAtomicInteger` moved to `std::atomic`, `ezResourceLock` cost 17 ns per call in Dev instead of 9 ns.

Dev now uses `/Ob2` like Shipping: `ezResourceLock` takes 11 ns. The team should check that debugging Dev builds is still acceptable, since more code is inlined now.

### 8. ezEngine's GPU passes are expensive in this scene

With the CPU side fixed, the static cases are limited by the GPU. On their machine ezEngine's depth prepass takes 10.2 ms against the other engine's 5.3 ms, forward 17.1 against 9.2 ms, and shadows 9.1 against 0.9 ms. ezEngine renders 4 shadow cascades here, and the other engine's shadow settings (cascades, resolution, filtering) are unknown, so the shadow numbers may not compare like for like; ezEngine may just render higher quality shadows. Measuring ezEngine with shadows off (`-noshadows`) and without MSAA would show how much of its GPU time depends on these settings. This has not been investigated.

### 9. D3D11 is not faster than Vulkan

All numbers above use Vulkan. With `EZ_BUILD_D3D11=ON` and `RunBenchmark.ps1 -Renderer DX11`:

| Case       | Vulkan, Shipping | DX11, Shipping | Vulkan GPU, Dev (depth / forward / shadows) | DX11 GPU, Dev (depth / forward / shadows) |
| ---------- | ---------------: | -------------: | ------------------------------------------- | ----------------------------------------- |
| rest100k   |             20.3 |           23.7 | 5.1 / 9.0 / 5.6                             | 6.6 / 9.1 / 7.4                           |
| bob1k100k  |             20.1 |           23.7 | 5.1 / 9.0 / 5.6                             | 6.6 / 9.0 / 7.4                           |
| bobAll100k |             47.0 |           44.7 | 5.0 / 8.9 / 5.2                             | 6.8 / 9.1 / 7.2                           |
| unique32k  |            101.6 |          109.5 | 6.2 / 14.5 / 9.1                            | not meaningful                            |

Times in ms, median of 3 runs. The GPU bound static cases are about 17% slower with DX11, because its depth prepass and shadow passes take about 30% longer. bobAll100k is the same within noise (Vulkan varies between 42 and 47 ms between runs). unique32k is about 8% slower on the CPU side.

DX11's GPU frame scope measures actual GPU time (bobAll100k: 24.8 ms GPU against 49 ms CPU in Dev), while Vulkan's follows the CPU frame time. Its per-pass timings in unique32k (32 / 53 / 42 ms) look inflated though, probably because the timestamps include waiting for the CPU to submit.

### 10. Each view is extracted by a single thread

Every view's extraction (finding visible objects, extracting, sorting, batching) runs as one task. In this scene there are two views with objects, the main view and one shadow cascade, so two threads do all the per-object work while the other worker threads of this 20-thread CPU wait. Splitting a view's visible objects into chunks that are extracted on several worker threads, each into its own list that is merged before sorting, would probably be the largest single gain for the dynamic case. It overlaps with finding 2. Not measured.

A rough plan: keep finding visible objects per view; split the visible list into chunks and run `ezTaskSystem::ParallelFor` over them; each chunk extracts with its own `ezMsgExtractRenderData` into its own per-category lists; the lists are appended to the view's data in chunk order and then sorted and batched as today. A cvar would keep single-threaded extraction available for measuring. The open problems:

- Every `OnMsgExtractRenderData` handler must be safe to run for several objects of the same view at once. Today only different views run in parallel. LOD selection writes `mutable` members, Kraut requests meshes from its generator, particles and the debug renderer share state.
- Only `ezVisibleObjectsExtractor` can be split this way. The light extractors collect per view and would stay serial.
- Each chunk thread needs the world's read marker. Whether several threads can hold it at once is not checked.
- Dev-only statistics counters would race, and sorting and batching stay serial per view, so the gain is smaller than the thread count suggests.

Because it makes single-threaded costs harder to measure, it comes after the single-threaded optimizations (sorting, batching, resource locks).

### 11. Batching calls virtual functions for every render data (partly fixed on the branch)

After sorting, `ezExtractedRenderData::SortAndBatchCategory` called `GetDynamicRTTI()`, the virtual `CanBatch()` and `IsDerivedFrom<ezInstanceableRenderData>()` for every element, about 2 ms per view for 100k render data.

The fix checks the type once per batch, reserves the data offsets array and prefetches the render data a few elements ahead, since nearly every access in sorted order is a cache miss. 2.15 → 1.50 ms per view (dynamic), 1.87 → 1.38 ms (static). What remains is reading every render data and the virtual `CanBatch()` call. Storing what batching needs in the sortable entries would avoid touching the render data at all, at the cost of a larger sort.

### 12. Smaller per-object costs (fixed on the branch)

Two locks were taken for every object, both usually uncontended:

- The per-thread frame allocators locked their mutex for every allocation. The fix adds `ezLinearAllocator::SetThreadSafe()`, and the per-thread allocators don't lock anymore: only their own thread allocates from them, and `Swap()` and `Reset()` run while no thread allocates.
- `ezGALDynamicBuffer::MapFirstElementsForWriting` locked the buffer's mutex to extend the dirty range. The fix skips the mutex while the buffer has no temp data (it hasn't grown this frame) and extends a separate dirty range with atomic min/max, which the upload merges.

Together, one view with 100k dynamic objects: extraction 11.9 → 9.4 ms, frame 23.9 → 20.8 ms (without instrumentation). A/B runs with both views in Shipping split this up: the lock-free dirty range saves about 2.3 ms (24.3 → 22.0 ms), the allocator lock only about 0.3 ms. The earlier claim that `ezRenderWorld::GetFrameCounter()` is a DLL call per object was wrong: it is an inline read of a static variable.

### 13. Dev builds are slower than Shipping in the dynamic case

bobAll100k takes 27.7 ms in Dev and 24.7 ms in Shipping. Dev adds profiling scopes, development-only members such as `ezMeshRenderData::m_FallbackGlobalBBox` and the debug visualization checks in the extractors. Not important for shipped games, but it distorts measurements made in Dev, which is the configuration used to investigate.

## Methodology and What Was Ruled Out

- **Instrumentation:** `RendererCore/Pipeline/ExtractStats.h` times the steps of extraction with `rdtsc` into thread-local counters, printed in the sample's `-measure` report. It also times the render side per draw. It is compiled into Dev builds and enabled with `-xstat`, but off by default, because it costs a lot once the per-object work is small: with one view and 100k dynamic objects, `VisibleObjectsExtractor` took 27.7 ms instrumented and 11.7 ms without. Use it to compare steps with each other, and measure gains without it.
- **Microbenchmarks:** `RenderStressTest -microbench` times single steps on one thread and on two threads at once, with control loops, to tell contention from plain cost.
- **Contention vs. CPU effects:** sorting and batching cost the same per view with one or two views, so the slowdowns with two views are not caused by E-cores or hyper-threading.
- **Occlusion culling:** not involved. The software rasterizer only runs once occluders were rasterized, and `FindVisibleObjects` takes about 2 ms per frame in total.
- **Reference count false sharing:** padding `m_iReferenceCount` onto its own 64- or 128-byte cache line changed nothing. The contention on resource locks came from the atomic read.
- **Git history:** no single change in the last 2-3 years explains a large slowdown. The only regression found is the render instance data refactor (`b8e6103839`, 2025-11), which moved writing per-instance data into extraction behind global locks. The frame allocator mutex (2015), the atomic read (2015) and the cache limit (2018) are old. A likely reason that 100k dynamic objects used to reach 60 Hz is that render data held fewer resource handles and there was no shadow view extracting in parallel.

## Next Steps

- [ ] Review the borrowed handles and the render data destructor opt-out (finding 1).
- [ ] Decide whether per-object extraction work should run once per frame instead of once per view (finding 2).
- [ ] Extract each view on several worker threads (finding 10).
- [ ] Review the `ezSorting::QuickSort` change and the radix sort (finding 3).
- [ ] Decide whether batching should avoid reading the render data (finding 11).
- [ ] Review the lock-free per-thread frame allocators and dirty range (finding 12).
- [ ] Replace the cache limit experiment with a real solution (finding 5).
- [ ] Review the per-draw fixes, and decide how to reduce the number of draws or the cost per draw (finding 6).
- [ ] Check that Dev builds with `/Ob2` are still fine to debug (finding 7).
- [ ] Look into the GPU cost of the depth prepass, forward and shadow passes (finding 8).
- [ ] Decide whether to move to C++20, to implement the free `ezAtomicUtils` functions with `std::atomic_ref`. `ezAtomicInteger` and `ezAtomicBool` now wrap `std::atomic<T>`, so they are correct and fast on every platform. The free functions work on plain integers, which only `std::atomic_ref` (C++20) covers portably, so they stay platform specific, with the plain load on x86 only.
