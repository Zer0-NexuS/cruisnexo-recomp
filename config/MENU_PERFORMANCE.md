# D35 menu transitions and attract camera

The Vulkan layout pass now uploads command data only. The renderer copies
its 8 KiB summary between GPU buffers and continues rendering without a
CPU readback. The controlled cross-batch fixture removed a duplicate
16 MiB texture upload and produced identical output with zero Vulkan
validation errors. These measurements do not establish Windows frame time.

All 97 PC menu rows across 15 pages were exercised at each internal
resolution in the diagnostic audit. A separate native replay reached Track
Select, Transmission Select, Car Select, the fade and the Mars grid.

Records foreground art stays in the center 4:3 area even when its draws
precede the background during an exit. The attract roadside camera holds
for 90 guest updates instead of 180 so the moving camera takes over before
the course advances out of the old view.

## Historical D26 audit

The local startup replay reached the game's ready point in **12.13 seconds**, down from **15.29 seconds** in D25 (a **20.7%** reduction). D26 batched 14,768,469 startup audio status polls while preserving their original virtual timestamps. It also reuses the verified ROM preflight during startup. The game reached the same ready cycle. CPU and bus digests, DSP instruction counts, PCM bytes and the final reference frame matched at the end of the 14-second replay.

## PC options menu

All 95 static rows were selected at both 720p and 1080p across 12 pages. The audit exercised local actions and disabled controls, including video, sound, steering, both remap pages, service entry, and online page navigation. Text rows entered and exited edit mode. The resolution row was selected and drawn at both sizes. The actual Vulkan resolution switch and online request latency require a Windows hardware session and a lobby endpoint.

| Audit output | Selection p95 | Slowest local callback | CPU draw p95 of per-row medians |
|---|---:|---:|---:|
| 720p | 0.009 ms | 0.431 ms | 9.73 ms |
| 1080p | 0.017 ms | 0.546 ms | 23.14 ms |


## Arcade selection screens

The original ROM ran through selection and race entry using replayed cabinet inputs. The samples below measure wall time between guest frames in the Linux CPU reference renderer. They include host scheduling and diagnostic capture overhead and cannot qualify Windows GPU frame rate.

| Screen | Frames | Median | p95 | Worst |
|---|---:|---:|---:|---:|
| Title and attract | 286 | 10.86 ms | 22.24 ms | 39.00 ms |
| Track Select, steady | 166 | 7.80 ms | 19.42 ms | 81.60 ms |
| Track Select, scrolling | 337 | 9.70 ms | 18.18 ms | 48.20 ms |
| Track confirmation | 97 | 14.84 ms | 28.74 ms | 34.40 ms |
| Transmission Select, Automatic | 68 | 17.16 ms | 31.61 ms | 34.20 ms |
| Car Select, steady | 86 | 15.41 ms | 23.78 ms | 63.35 ms |
| Car confirmation and fade | 146 | 15.74 ms | 27.07 ms | 58.90 ms |
| Grid and countdown | 234 | 15.43 ms | 43.03 ms | 115.59 ms |
| Track Select, full highlight sweep | 286 | 10.52 ms | 18.93 ms | 24.41 ms |
| Car Select, four-model sweep | 428 | 15.26 ms | 22.62 ms | 61.54 ms |
| Transmission Select, option input probe | 103 | 20.01 ms | 34.91 ms | 46.36 ms |

Track names confirmed in visual captures: Atlantis, Vegas, India, Amazon, Alaska, Cruise Exotica, Korea, Sahara, Mars, Holland, Tibet.

Car names confirmed in visual captures: Jeep, Prowler, Corvette, Hummer.

The sweep visually confirmed all 11 Track Select highlights, four car models in the default roster, and Automatic through race entry. The Manual icon was rendered; replayed wheel, camera, shifter and pedal inputs did not confirm a Manual selection. Driver-specific or unlocked cars were outside the verified roster.


The Windows build retains hardware Vulkan and the original gameplay clock. The Linux overlay fixture uses software drawing to exercise rows without a GPU. Individual row timings, frame measurements and boot parity are in the attached audit package.
