# Multimedia Video Segmentation Project Plan

## 1. Goal

Build an end-to-end offline system that analyzes long-form video and produces a temporal "content map" that separates core content from non-content, then uses that metadata in a custom player for navigation and skipping.

For the current dataset, the first milestone is a reliable binary segmentation system:

- `content`
- `ad`

After the binary version is working well, the system can be extended to detect other non-content categories such as intro, outro, recap, transition, dead air, or self-promotion.

## 2. What The Provided Data Suggests

The current materials indicate a practical first version focused on inserted advertisement detection:

- `videos_with_ads-20260418T023949Z-3-001.zip` contains 5 MP4 videos.
- `video_info-20260418T023939Z-3-001.zip` contains 5 JSON metadata files with ground-truth segment timing.
- Each sample contains 3 inserted ad segments.
- The JSON files provide exact ad boundaries and full timeline segments.

This is useful because it gives us:

- evaluation labels
- a concrete segmentation target
- a fast path to a working demo player
- a clean baseline before expanding to broader non-content taxonomy

## 3. Project Definition

### Required outcome

The completed project should support the following workflow:

1. Input a long-form video.
2. Extract multimodal features from video, audio, and optionally transcript text.
3. Predict temporal segments and assign labels.
4. Save output as structured metadata.
5. Load the metadata into a custom player.
6. Let the user play, pause, jump, skip non-content, and inspect the content map.

### Recommended scope for this project

Phase 1 scope:

- binary segmentation: `content` vs `ad`
- offline processing only
- local web-based player
- evaluation on the 5 labeled test videos

Phase 2 scope:

- finer labels: `intro`, `outro`, `promo`, `recap`, `dead_air`
- improved temporal smoothing
- user review/edit interface
- richer explanations in the player UI

## 4. Success Criteria

The project is successful if it can demonstrate all of the following:

- ingest a video and process it offline
- use multiple modalities, not only one signal
- generate segment metadata with timestamps
- identify ad/non-content intervals reasonably accurately
- visualize those intervals in a custom player timeline
- allow skipping or content-only viewing
- compare predictions against ground truth for quantitative evaluation

## 5. Working Assumptions

- The current dataset is enough to build and demonstrate a strong baseline.
- Ground truth is reliable and should be used for evaluation and early player development.
- The first deliverable should prioritize robustness and demo quality over model complexity.
- The player can initially read precomputed JSON metadata before full automation is complete.

## 6. Recommended System Architecture

### 6.1 High-level pipeline

1. Data ingestion
2. Metadata normalization
3. Feature extraction
4. Window-level scoring/classification
5. Temporal post-processing
6. Segment JSON generation
7. Player visualization and controls
8. Evaluation and error analysis

### 6.2 Core components

#### A. Dataset preparation

- unzip source archives
- organize videos and labels
- normalize JSON annotations into one common schema
- optionally create train/validation/test splits if additional data is added later

#### B. Multimodal feature extraction

Possible feature groups:

- visual
  - frame color histogram
  - edge density
  - motion magnitude between sampled frames
  - shot-change frequency
  - static overlay/logo cues if useful later
- audio
  - RMS energy
  - zero crossing rate
  - spectral centroid / bandwidth
  - MFCCs
  - silence ratio
  - music vs speech cues if feasible
- text/speech
  - ASR transcript per time window
  - keyword spotting for ad language
  - repetition / template phrasing
  - speech rate or pause patterns
- temporal/contextual
  - segment duration prior
  - boundary continuity
  - distance from start/end of video

#### C. Classifier / detector

Recommended progression:

1. rule-based baseline
2. traditional ML baseline
3. improved multimodal fusion model

Examples:

- rule-based heuristics on audio + visual change
- logistic regression / random forest / XGBoost on aggregated features
- simple sequence model or temporal smoothing layer for contiguous prediction

#### D. Segment generation

- classify fixed windows, such as 1s or 2s windows
- merge adjacent windows with same predicted label
- remove tiny noisy segments
- adjust boundaries
- emit final timeline JSON

#### E. Player

- synchronized video/audio playback
- timeline with color-coded segments
- current segment label display
- click-to-seek on timeline
- `skip current ad`
- `next segment`
- `play content only`
- optional panel showing detected intervals and confidence

## 7. Concrete Development Phases

## Phase 0 - Environment and repository setup

Deliverables:

- basic project directory structure
- reproducible setup instructions
- dependency list

Tasks:

- create folders for data, scripts, models, outputs, player, docs
- choose implementation stack
  - Python for analysis pipeline
  - FFmpeg / OpenCV / librosa or equivalent for media processing
  - optional Whisper or another ASR tool for transcripts
  - simple HTML/CSS/JS player, or React if needed
- write setup instructions in README

## Phase 1 - Data unpacking and annotation normalization

Deliverables:

- extracted videos
- extracted JSON labels
- normalized segment files

Tasks:

- unzip both archives
- inspect each JSON schema carefully
- convert all labels into a standard internal format, for example:

```json
{
  "video_id": "test_001",
  "duration": 1458.603,
  "segments": [
    {"start": 0.0, "end": 106.159, "label": "content"},
    {"start": 106.159, "end": 224.395, "label": "ad"}
  ]
}
```

- generate a dataset index file listing all videos, labels, and durations

## Phase 2 - Player-first prototype using ground truth

Deliverables:

- a working local player that reads known segment JSON
- timeline visualization using true labels

Tasks:

- build a simple player UI first, before auto-detection is finished
- load one MP4 and its segment JSON
- render a horizontal segment map
- add skip controls
- support content-only playback mode

Why this phase matters:

- it guarantees a strong demo foundation early
- it separates UI work from model uncertainty
- it makes later integration much easier

## Phase 3 - Baseline feature extraction

Deliverables:

- scripts that extract windowed visual/audio/text features
- saved feature tables for each video

Tasks:

- decide window size, such as 1 second or 2 seconds
- sample frames per window
- compute visual statistics
- extract audio features aligned to the same windows
- optionally run ASR and align transcript snippets to windows
- save features in CSV, JSON, or parquet

Recommended first implementation:

- visual: frame difference + histogram summary
- audio: RMS + MFCC summary + silence fraction
- text: optional for version 1 if ASR setup is heavy

## Phase 4 - Baseline detector

Deliverables:

- first automatic `content` vs `ad` predictor
- predicted segments for all 5 videos

Tasks:

- train or tune a baseline model on extracted features
- if limited data makes full training weak, begin with a heuristic detector
- produce per-window predictions
- convert predictions to segments through merging and smoothing

Baseline options in order of practicality:

1. heuristic fusion
2. logistic regression / random forest
3. boosted trees

## Phase 5 - Evaluation framework

Deliverables:

- evaluation script
- result tables and charts
- qualitative error analysis notes

Tasks:

- compare predicted segments against ground truth
- compute metrics such as:
  - precision / recall / F1 at window level
  - segment-level overlap or IoU
  - boundary start/end error in seconds
  - total ad duration error
- produce confusion cases and failure examples

## Phase 6 - Improved multimodal reasoning

Deliverables:

- stronger detector using richer features or transcript cues
- visibly improved segmentation quality

Possible improvements:

- add ASR-based keyword features
- detect repeated patterns across videos
- add temporal smoothing using HMM/CRF or simple dynamic rules
- use shot boundary features more explicitly
- incorporate confidence calibration

## Phase 7 - Final player integration

Deliverables:

- player reading model predictions instead of only ground truth
- polished demo workflow

Tasks:

- integrate predicted JSON output
- allow switching between ground truth and predicted labels for comparison
- expose confidence and segment labels in the UI
- make interactions smooth and reliable for demo day

## Phase 8 - Final packaging and presentation

Deliverables:

- final demo script
- slides / report
- clear project narrative

Tasks:

- prepare architecture diagram
- show sample results from multiple videos
- include quantitative metrics and qualitative examples
- explain what worked, what failed, and future improvements

## 8. Suggested Directory Structure

```text
Final Project/
├── Plan.md
├── README.md
├── data/
│   ├── raw/
│   │   ├── videos/
│   │   └── labels/
│   ├── processed/
│   │   ├── normalized_labels/
│   │   ├── features/
│   │   └── predictions/
│   └── splits/
├── src/
│   ├── data/
│   │   ├── unzip_data.py
│   │   ├── normalize_labels.py
│   │   └── build_index.py
│   ├── features/
│   │   ├── video_features.py
│   │   ├── audio_features.py
│   │   ├── transcript_features.py
│   │   └── feature_fusion.py
│   ├── models/
│   │   ├── baseline_rules.py
│   │   ├── train_classifier.py
│   │   └── predict_segments.py
│   ├── postprocess/
│   │   └── smooth_segments.py
│   ├── eval/
│   │   └── evaluate.py
│   └── utils/
│       └── io.py
├── player/
│   ├── index.html
│   ├── app.js
│   ├── styles.css
│   └── sample_metadata/
├── outputs/
│   ├── figures/
│   ├── logs/
│   └── reports/
└── docs/
    ├── methodology.md
    └── demo_notes.md
```

## 9. File Formats To Standardize Early

### Normalized label format

Every video should end up with one metadata file containing:

- video id
- duration
- resolution
- source filename
- segment list
- optional confidence values

### Prediction format

Recommended output schema:

```json
{
  "video_id": "test_001",
  "source_video": "test_001.mp4",
  "model_version": "baseline_v1",
  "segments": [
    {
      "start": 106.2,
      "end": 224.4,
      "label": "ad",
      "confidence": 0.91
    }
  ]
}
```

This should be the same format the player consumes.

## 10. Recommended Technical Stack

### Analysis pipeline

- Python 3
- OpenCV for frame extraction and visual features
- FFmpeg for media probing / conversion
- librosa or torchaudio for audio features
- pandas / numpy for data handling
- scikit-learn for baseline models

### Optional transcript pipeline

- Whisper or faster-whisper for ASR

### Player

- HTML / CSS / JavaScript for the fastest path
- optionally React if the UI grows more complex

## 11. Initial Milestones

### Milestone 1

By the end of this milestone, we should have:

- extracted all data
- normalized all labels
- one working player that displays true segments

### Milestone 2

By the end of this milestone, we should have:

- extracted multimodal features
- produced automatic predictions on at least one sample video
- displayed predicted segments in the player

### Milestone 3

By the end of this milestone, we should have:

- evaluated on all 5 provided videos
- improved weak parts of the detector
- prepared demo-ready outputs

## 12. Risks And Mitigations

### Risk: Too little labeled data

Mitigation:

- start with heuristics and rule-based fusion
- use the provided labels mainly for evaluation and tuning
- focus on a strong proof-of-concept rather than overfitting a complex model

### Risk: ASR setup adds too much overhead

Mitigation:

- make transcript features optional in v1
- prioritize visual + audio multimodal baseline first

### Risk: Segment boundaries are noisy

Mitigation:

- add smoothing and minimum-duration constraints
- measure boundary error separately from coarse detection accuracy

### Risk: Demo failure due to UI instability

Mitigation:

- build player from ground truth first
- keep local assets and metadata preloaded
- avoid depending on network services during demo

## 13. Recommended Order Of Execution For Future Work

This is the execution order I should follow next:

1. unzip and organize the dataset
2. normalize JSON annotations
3. create the player prototype using ground truth segments
4. implement feature extraction pipeline
5. implement baseline detector
6. generate prediction JSON files
7. evaluate against ground truth
8. improve the detector with better multimodal fusion
9. polish the final player and demo flow

## 14. Minimum Viable Deliverable

If time becomes limited, the minimum viable version should still include:

- offline processing of the provided videos
- binary `content` vs `ad` segmentation
- JSON timeline output
- a player that visualizes segments and supports skipping ads
- a short evaluation on the 5 provided labeled videos

This minimum version would still satisfy the core spirit of the project: multimodal segmentation plus a practical navigation tool.

## 15. Stretch Goals

- detect intro/outro/promo/recap beyond ads
- build a human verification editor
- support summary labels for each segment
- add explanation cues in the player
- generalize to more video genres beyond the provided samples

## 16. Immediate Next Action

The next concrete implementation step should be:

- extract both zip files into a clean `data/raw/` structure
- convert all provided JSON files into a normalized segment schema
- then build the player against those normalized labels before starting model development
