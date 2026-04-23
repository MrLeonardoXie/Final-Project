#pragma once

#include <string>
#include <vector>

namespace project {

struct Segment {
    double start = 0.0;
    double end = 0.0;
    std::string label;
    double confidence = 1.0;
};

struct VideoMetadata {
    std::string videoId;
    std::string sourceVideo;
    std::string rawLabelFile;
    std::string normalizedLabelFile;
    std::string videoPath;
    double durationSeconds = 0.0;
    int width = 0;
    int height = 0;
    std::vector<Segment> segments;
};

struct FeatureWindow {
    double start = 0.0;
    double end = 0.0;
    std::vector<double> values;
    std::string label;
    double probabilityAd = 0.0;
};

struct VideoPrediction {
    std::string videoId;
    std::string modelVersion;
    std::vector<FeatureWindow> windows;
    std::vector<Segment> segments;
};

struct EvaluationMetrics {
    std::string videoId;
    double precision = 0.0;
    double recall = 0.0;
    double f1 = 0.0;
    double accuracy = 0.0;
    double adIoU = 0.0;
    double adDurationErrorSeconds = 0.0;
    double averageBoundaryErrorSeconds = 0.0;
};

}  // namespace project
