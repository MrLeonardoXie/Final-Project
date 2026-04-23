#pragma once

#include <string>
#include <vector>

namespace project {

struct MediaWindowFeature {
    double start = 0.0;
    double end = 0.0;
    double brightnessMean = 0.0;
    double brightnessStd = 0.0;
    double colorfulness = 0.0;
    double edgeDensity = 0.0;
    double motion = 0.0;
    double intraWindowMotion = 0.0;
    double histogramShift = 0.0;
    double shotChangeRatio = 0.0;
    double audioRms = 0.0;
    double audioZeroCrossRate = 0.0;
    double audioAbsMean = 0.0;
    double audioPeak = 0.0;
    double audioSilenceRatio = 0.0;
    double spectralCentroid = 0.0;
    double spectralBandwidth = 0.0;
    double spectralRolloff = 0.0;
    double audioDynamicRange = 0.0;
};

struct MediaProbeResult {
    double durationSeconds = 0.0;
    int width = 0;
    int height = 0;
    double fps = 0.0;
};

class MediaAnalyzer {
public:
    MediaProbeResult probe(const std::string& videoPath) const;
    std::vector<MediaWindowFeature> extractWindowFeatures(const std::string& videoPath, double windowSeconds) const;
};

std::vector<std::string> featureNames();
std::vector<double> featureVector(const MediaWindowFeature& feature);

}  // namespace project
