# Windows GPU stall diagnostics

Run after a Windows x64 build, from a Visual Studio x64 developer shell. The tools use Python 3.10+ with the standard library, MSVC, the Windows SDK and the same FFmpeg development package as the SDK build. No install or power configuration changes are needed.

## Compare scopes of contention

```powershell
python tools/gpu_diagnose.py --deck D:/fixtures/mixed.pptx --ffmpeg D:/dependencies/ff --repeat 2
```

Use a trusted, local copy of the soak fixture with four concurrent mixed-rate videos on slide 5. A plain static presentation will not generate the required frames. The runner builds a disposable DLL from a copy of the C++ sources in a new directory under `build/`. It uses the Rust library and FFmpeg delay-load import libraries from the existing build. The regular SDK has no diagnostic sleep hooks.

Each run plays 3.2 seconds of video plus startup and cleanup. Modes can be selected with `--modes baseline other_ffmpeg other_d3d`. The probe is a second process on the same adapter. It submits small D3D11 clears, flushes and waits for GPU completion. Both processes log raw QPC ticks. These timings include polling, OS scheduling and trace overhead.

| Mode | Intervention |
|---|---|
| baseline | No stall. Observe 875 ms from callback 75. |
| publish | Wait before publishing one texture. No device lock is held. |
| ffmpeg / d3d | Delay the publication thread while holding the FFmpeg D3D11VA lock or the D3D11 multithread lock. Output time includes the injected wait. |
| other_ffmpeg / other_d3d | Hold the lock on a separate thread while the publisher calls ReleaseSync. Inspect the measured release_sync span. |
| consumer | Sleep inside the host callback. |

The runner opens a uniquely named DxgKrnl ETW session with logman. Permission to record ETW is required. Use `--no-etw` for probe and SDK timings alone. The transient ETL can contain events from other processes. On successful extraction the script deletes it and retains only the test PIDs, thread IDs, QPC ticks and event metadata in events.csv. If a recording is interrupted, check for a residual local ETL and a session named D2FGpu followed by its unique identifier. Never stop unrelated sessions.

Review results.json, per-case summary.json and events.log. QueuePacket start counts (event 178) measure submissions, not completed frames. The independent probe checks completions. Spans under 1 ms are omitted except for video callbacks. A missing span does not establish a zero duration. Reject a mismatched adapter, missing QPC alignment, lost events or incomplete host run. Synthetic stalls classify symptoms. They do not exercise the physical display link.

## Correlate existing recordings

```powershell
python tools/gpu_history.py build/run1 build/run2 --output build/history.json
```

Run on the recording PC while the event logs are still available. Supply original directories containing DeckPreview soak CSVs. The output path must not exist. This read-only query of Windows logs matches Kernel-Power 566 and monitor-specific Kernel-PnP 1010 to increases above 250 ms in the recorded maximum frame gap. Times are estimates from file modification time and elapsed milliseconds. An unchanged running maximum may hide another, smaller stall. No event correlation proves a particular call stack.
