#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "common/types.h"

namespace project {

class ProjectPipeline {
public:
    explicit ProjectPipeline(std::filesystem::path root);

    void extractArchives() const;
    std::vector<VideoMetadata> normalizeLabels() const;
    void extractFeatures(double windowSeconds = 1.0) const;
    void predict(double windowSeconds = 1.0) const;
    void evaluate(double windowSeconds = 1.0) const;
    void buildPlayerManifest() const;
    void runAll(double windowSeconds = 1.0) const;

private:
    std::filesystem::path root_;
    std::filesystem::path rawVideoDir_;
    std::filesystem::path rawLabelDir_;
    std::filesystem::path normalizedLabelDir_;
    std::filesystem::path featureDir_;
    std::filesystem::path predictionDir_;
    std::filesystem::path reportsDir_;
    std::filesystem::path playerDir_;

    std::vector<VideoMetadata> loadNormalizedVideos() const;
};

}  // namespace project
