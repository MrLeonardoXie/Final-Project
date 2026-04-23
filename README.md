# Multimedia Video Segmentation Project

This project implements the CSCI 576 final project as an end-to-end offline system for multimodal segmentation of long-form video into `content` and `ad`, then visualizes the result in a custom local player.

The implementation follows `Plan.md` and the requirements in `Project_Spring2026.pdf`:

- ingest long-form videos offline
- use multiple modalities in analysis
- generate segment metadata
- provide a player with interactive timeline and skip controls
- evaluate prediction quality against labeled ground truth

## Stack

- C++17 for the core pipeline
- Objective-C++ bridges for macOS-native media access
  - `AVFoundation` for frame and audio extraction
  - `Foundation` for JSON parsing/writing
- HTML/CSS/JavaScript for the player UI
- CMake for builds

## What The Pipeline Does

1. Extracts the provided zip archives into `data/raw/`.
2. Normalizes annotation JSON into a common schema in `data/processed/normalized_labels/`.
3. Extracts multimodal features per 1 second window:
   - visual brightness and contrast
   - colorfulness
   - edge density
   - inter-window motion
   - intra-window motion, histogram shift, shot-change ratio
   - audio RMS, zero-crossing rate, mean absolute amplitude, peak amplitude
   - silence ratio, spectral centroid, spectral bandwidth, spectral rolloff, dynamic range
   - temporal context features based on position within the video
4. Trains a leave-one-video-out standardized nearest-centroid baseline.
5. Produces predicted `content` vs `ad` segments with segment-level post-processing that favors well-separated ad candidates with strong boundaries.
6. Evaluates predictions and writes reports.
7. Generates `player/manifest.json` for the local demo player.

## Directory Layout

```text
.
├── CMakeLists.txt
├── serve_player.py
├── src/
│   ├── common/
│   ├── media/
│   └── pipeline/
├── data/
│   ├── raw/
│   └── processed/
├── outputs/reports/
├── player/
├── docs/
├── Plan.md
└── Project_Spring2026.pdf
```

## Quick Start

From the project root:

```bash
cmake -S . -B build
cmake --build build
./build/multimedia_segmenter run-all
python3 serve_player.py 8000
```

Then open:

```text
http://localhost:8000/player/
```

If the processed data and prediction files already exist, you can skip `run-all` and only start the player server:

```bash
python3 serve_player.py 8000
```

## Build

```bash
cmake -S . -B build
cmake --build build
```

The executable will be `build/multimedia_segmenter`.

## Run The Full Pipeline

```bash
./build/multimedia_segmenter run-all
```

You can also run each stage separately:

```bash
./build/multimedia_segmenter extract
./build/multimedia_segmenter normalize
./build/multimedia_segmenter features
./build/multimedia_segmenter predict
./build/multimedia_segmenter evaluate
./build/multimedia_segmenter manifest
```

Optional: override the window size in seconds.

```bash
./build/multimedia_segmenter run-all 1.0
```

## Outputs

- Normalized labels: `data/processed/normalized_labels/`
- Window features: `data/processed/features/`
- Predictions: `data/processed/predictions/`
- Dataset index: `data/processed/dataset_index.json`
- Evaluation JSON: `outputs/reports/evaluation.json`
- Evaluation markdown: `outputs/reports/evaluation.md`
- Player manifest: `player/manifest.json`

## Launch The Player

After running the pipeline, start the local player server from the project root:

```bash
python3 serve_player.py 8000
```

Then open:

```text
http://localhost:8000/player/
```

Important: start the server from the project root, not from the `player/` folder. The player manifest uses relative paths to load videos, labels, and predictions:

```text
../data/raw/videos/
../data/processed/predictions/
../data/processed/normalized_labels/
```

Do not use the default Python server for this project:

```bash
python3 -m http.server 8000
```

The default server may not correctly support HTTP Range requests for large MP4 files. Browser video seeking, timeline dragging, `Jump`, `Skip Current Ad`, and `Next Segment` need Range support. The included `serve_player.py` server returns `206 Partial Content` responses so video seeking works reliably.

If port `8000` is already in use, choose another port:

```bash
python3 serve_player.py 8080
```

Then open:

```text
http://localhost:8080/player/
```

If the browser still shows old behavior after code changes, force-refresh the page:

```text
Cmd + Shift + R
```

on macOS, or:

```text
Ctrl + Shift + R
```

on Windows/Linux.

## Using The Player

The player supports:

- selecting any of the five provided videos
- switching between ground truth and prediction metadata
- interactive segment timeline
- seek by clicking a segment
- seek by clicking or dragging the timeline
- skip current ad
- skip to next segment
- content-only playback mode

Recommended demo workflow:

1. Open `http://localhost:8000/player/`.
2. Select a video from the `Video` dropdown.
3. Use the `Metadata` dropdown to switch between `Prediction` and `Ground Truth`.
4. Click or drag the colored timeline to seek within the video.
5. Use `Jump` in the segment panel to move to a specific segment.
6. Use `Skip Current Ad` while the current segment is an ad.
7. Use `Next Segment` to move to the start of the next segment.
8. Enable `Content Only` to automatically skip ad regions during playback.

Notes on controls:

- `Skip Current Ad` only skips when the current segment is labeled `ad`.
- `Next Segment` moves to the start of the next content/ad segment.
- The browser's native video scrubber should also work when served through `serve_player.py`.
- If `Content Only` is enabled, manually seeking into an ad region will immediately skip to the end of that ad. Turn it off when inspecting ad boundaries.

## Presentation Notes

The project summary and report-ready talking points are in:

```text
Presetation.md
```

This file includes the project goal, pipeline overview, features, model method, post-processing strategy, final metrics, demo suggestions, limitations, and future work.

## Notes

- The current implementation intentionally starts with the binary taxonomy supported strongly by the provided labels: `content` vs `ad`.
- The code is structured so more classes can be added later by extending normalization, training, and player color mappings.
- The player is web-based because browser video playback is the most practical way to satisfy the synchronized playback and timeline interaction requirement, while the analysis pipeline remains C++.
