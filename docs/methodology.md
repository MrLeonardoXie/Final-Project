# Methodology

This implementation follows a practical baseline strategy aligned with the project prompt.

## Problem framing

- Operational taxonomy: `content` vs `ad`
- Reason: the provided labels contain exact ad boundaries and full timeline segments for all five videos

## Multimodal signals

The pipeline uses both visual and audio features for each fixed window.

### Visual

- brightness mean
- brightness standard deviation
- colorfulness
- edge density
- motion between adjacent sampled frames
- intra-window frame difference
- grayscale histogram shift
- shot-change ratio from multiple frames per window

### Audio

- RMS energy
- zero crossing rate
- mean absolute amplitude
- peak amplitude
- silence ratio
- spectral centroid
- spectral bandwidth
- spectral rolloff
- dynamic range

### Temporal context

- relative position in the video
- midpoint ratio
- distance to nearest edge
- window duration

## Classifier

- Leave-one-video-out standardized nearest-centroid classifier
- Each test video is predicted using the other four as training data
- A fixed threshold and neighborhood smoothing convert probabilities into segments
- This avoids trivially fitting and predicting on the same video while staying lightweight in C++

## Post-processing

- majority-style smoothing across neighboring windows
- segment merging
- minimum segment duration enforcement
- boundary-aware ad candidate scoring from coarse segments
- separation prior so selected ad candidates are not clustered too closely together
- fixed-count selection of the strongest ad intervals for this dataset's inserted-ad setting

## Evaluation

- ad precision / recall / F1
- overall accuracy
- ad IoU
- ad duration error in seconds
- average boundary error in seconds
