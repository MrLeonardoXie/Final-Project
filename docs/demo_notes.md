# Demo Notes

## Recommended demo flow

1. Run `./build/multimedia_segmenter run-all`
2. Open `outputs/reports/evaluation.md`
3. Start `python3 -m http.server 8000`
4. Open `http://localhost:8000/player/`
5. Show one video with `Ground Truth`
6. Switch to `Prediction`
7. Toggle `Content Only`
8. Click `Skip Current Ad`
9. Show the segment list and the colored timeline

## Talking points

- The system is offline and deterministic.
- The pipeline uses multiple modalities, not transcript alone or frame labels alone.
- The player consumes the same JSON schema used by the prediction pipeline.
- The current dataset supports a strong binary ad segmentation baseline and leaves room for future taxonomy expansion.
