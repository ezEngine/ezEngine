Added Unbounded Profiling Recording

## Profiling

* Added `SetUnboundedRecording()` and `GetUnboundedRecording()` to `ezProfilingSystem`.
* Added `ProfilingBuffer` to wrap the existing fixed ring buffer and an append-only single-producer, single-consumer buffer.
* Unbounded buffers use 1 MB reverse-linked chunks. Capture is beset effort while allowing producers to continue while a capture is taken.
* Switching modes clears data from the previous mode. The current chunk in unbounded mode is never cleared to prevent use after free on concurrent writes.
* Uses POD assignment when copying captured CPU and GPU scopes instead of manual copy.

## Tests

* Added tests for bounded wraparound, unbounded retention across chunks, mode switching, clear behavior, GPU retention, and concurrent capture.

Scope write benchmark on my laptop, 8 threads with 250,000 scopes per thread, median of 7 alternating runs:

| Mode | Before | After | Change |
| --- | ---: | ---: | ---: |
| Bounded | 172.5M scopes/s | 182.8M scopes/s | +6.0% |
| Unbounded | n/a | 64.3M scopes/s | new |

You may ask, why is the new code faster if it needs to read an atomic on every write? I removed one `ezThreadUtils::IsMainThread()` in the hot path so new feature is basically free!
