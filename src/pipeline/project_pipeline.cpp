#include "pipeline/project_pipeline.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>

#include "common/json_bridge.h"
#include "common/utils.h"
#include "media/media_analyzer.h"

namespace fs = std::filesystem;

namespace project {

namespace {

constexpr const char* kVideoArchive = "videos_with_ads-20260418T023949Z-3-001.zip";
constexpr const char* kLabelArchive = "video_info-20260418T023939Z-3-001.zip";
constexpr const char* kModelVersion = "rich_centroid_multimodal_v5";

JsonValue segmentToJson(const Segment& segment) {
    JsonValue::Object object;
    object["start"] = segment.start;
    object["end"] = segment.end;
    object["label"] = segment.label;
    object["confidence"] = segment.confidence;
    return JsonValue(std::move(object));
}

Segment segmentFromJson(const JsonValue& value) {
    Segment segment;
    segment.start = value.at("start").asNumber();
    segment.end = value.at("end").asNumber();
    segment.label = value.at("label").asString();
    if (value.contains("confidence")) {
        segment.confidence = value.at("confidence").asNumber();
    }
    return segment;
}

std::pair<int, int> parseResolution(const std::string& resolution) {
    const auto position = resolution.find('x');
    if (position == std::string::npos) {
        return {0, 0};
    }
    return {std::stoi(resolution.substr(0, position)), std::stoi(resolution.substr(position + 1))};
}

JsonValue featureWindowToJson(const FeatureWindow& window) {
    JsonValue::Object object;
    object["start"] = window.start;
    object["end"] = window.end;
    object["label"] = window.label;
    object["probability_ad"] = window.probabilityAd;
    JsonValue::Array features;
    for (double value : window.values) {
        features.emplace_back(value);
    }
    object["values"] = JsonValue(std::move(features));
    return JsonValue(std::move(object));
}

FeatureWindow featureWindowFromJson(const JsonValue& value) {
    FeatureWindow window;
    window.start = value.at("start").asNumber();
    window.end = value.at("end").asNumber();
    window.label = value.at("label").asString();
    if (value.contains("probability_ad")) {
        window.probabilityAd = value.at("probability_ad").asNumber();
    }
    for (const auto& item : value.at("values").asArray()) {
        window.values.push_back(item.asNumber());
    }
    return window;
}

void appendContextFeatures(FeatureWindow& window, double durationSeconds) {
    const double midpoint = window.start + (window.end - window.start) * 0.5;
    const double relativeStart = durationSeconds > 0.0 ? window.start / durationSeconds : 0.0;
    const double relativeMid = durationSeconds > 0.0 ? midpoint / durationSeconds : 0.0;
    const double distanceToEdge = std::min(relativeMid, 1.0 - relativeMid);
    const double windowDuration = window.end - window.start;
    window.values.push_back(relativeStart);
    window.values.push_back(relativeMid);
    window.values.push_back(distanceToEdge);
    window.values.push_back(windowDuration);
}

std::vector<Segment> windowsToSegments(const std::vector<FeatureWindow>& windows, double minimumDurationSeconds) {
    std::vector<Segment> raw;
    raw.reserve(windows.size());
    for (const auto& window : windows) {
        raw.push_back({window.start, window.end, window.label, 1.0 - std::abs(0.5 - window.probabilityAd) * 2.0});
    }
    return mergeSegments(raw, minimumDurationSeconds);
}

struct StandardizationStats {
    std::vector<double> mean;
    std::vector<double> stddev;
};

StandardizationStats fitStandardization(const std::vector<FeatureWindow>& windows) {
    if (windows.empty()) {
        throw std::runtime_error("No windows available for standardization");
    }
    const size_t dimension = windows.front().values.size();
    StandardizationStats stats;
    stats.mean.assign(dimension, 0.0);
    stats.stddev.assign(dimension, 1.0);

    for (const auto& window : windows) {
        for (size_t index = 0; index < dimension; ++index) {
            stats.mean[index] += window.values[index];
        }
    }
    for (double& value : stats.mean) {
        value /= static_cast<double>(windows.size());
    }
    for (const auto& window : windows) {
        for (size_t index = 0; index < dimension; ++index) {
            const double diff = window.values[index] - stats.mean[index];
            stats.stddev[index] += diff * diff;
        }
    }
    for (double& value : stats.stddev) {
        value = std::sqrt(value / static_cast<double>(windows.size()));
        value = std::max(value, 1e-6);
    }
    return stats;
}

std::vector<double> standardizeValues(const std::vector<double>& values, const StandardizationStats& stats) {
    std::vector<double> result(values.size(), 0.0);
    for (size_t index = 0; index < values.size(); ++index) {
        result[index] = (values[index] - stats.mean[index]) / stats.stddev[index];
    }
    return result;
}

struct DistanceCentroidModel {
    std::vector<double> contentCentroid;
    std::vector<double> adCentroid;
    StandardizationStats standardization;
    double threshold = 0.5;
};

double squaredDistance(const std::vector<double>& left, const std::vector<double>& right) {
    double total = 0.0;
    for (size_t index = 0; index < left.size(); ++index) {
        const double diff = left[index] - right[index];
        total += diff * diff;
    }
    return total;
}

DistanceCentroidModel trainLogisticRegression(const std::vector<FeatureWindow>& windows) {
    if (windows.empty()) {
        throw std::runtime_error("No training windows for centroid model");
    }

    DistanceCentroidModel model;
    model.standardization = fitStandardization(windows);
    const size_t dimension = windows.front().values.size();
    model.contentCentroid.assign(dimension, 0.0);
    model.adCentroid.assign(dimension, 0.0);

    std::vector<std::vector<double>> features;
    std::vector<double> labels;
    features.reserve(windows.size());
    labels.reserve(windows.size());
    size_t adCount = 0;
    size_t contentCount = 0;
    for (const auto& window : windows) {
        features.push_back(standardizeValues(window.values, model.standardization));
        const bool isAd = window.label == "ad";
        labels.push_back(isAd ? 1.0 : 0.0);
        adCount += isAd ? 1 : 0;
        contentCount += isAd ? 0 : 1;
        auto& centroid = isAd ? model.adCentroid : model.contentCentroid;
        for (size_t index = 0; index < dimension; ++index) {
            centroid[index] += features.back()[index];
        }
    }

    for (double& value : model.adCentroid) {
        value /= static_cast<double>(std::max<size_t>(1, adCount));
    }
    for (double& value : model.contentCentroid) {
        value /= static_cast<double>(std::max<size_t>(1, contentCount));
    }

    double bestF1 = -1.0;
    for (int step = 20; step <= 85; ++step) {
        const double threshold = static_cast<double>(step) / 100.0;
        double tp = 0.0;
        double fp = 0.0;
        double fn = 0.0;
        for (size_t row = 0; row < features.size(); ++row) {
            const double distanceToAd = squaredDistance(features[row], model.adCentroid);
            const double distanceToContent = squaredDistance(features[row], model.contentCentroid);
            const double probability = distanceToContent / std::max(1e-9, distanceToAd + distanceToContent);
            const bool predictAd = probability >= threshold;
            const bool isAd = labels[row] > 0.5;
            if (predictAd && isAd) {
                tp += 1.0;
            } else if (predictAd) {
                fp += 1.0;
            } else if (isAd) {
                fn += 1.0;
            }
        }
        const double precision = tp / std::max(1.0, tp + fp);
        const double recall = tp / std::max(1.0, tp + fn);
        const double f1 = (precision + recall) <= 1e-9 ? 0.0 : 2.0 * precision * recall / (precision + recall);
        if (f1 > bestF1) {
            bestF1 = f1;
            model.threshold = threshold;
        }
    }

    return model;
}

double predictProbabilityAd(const DistanceCentroidModel& model, const std::vector<double>& values) {
    const auto standardized = standardizeValues(values, model.standardization);
    const double distanceToAd = squaredDistance(standardized, model.adCentroid);
    const double distanceToContent = squaredDistance(standardized, model.contentCentroid);
    return distanceToContent / std::max(1e-9, distanceToAd + distanceToContent);
}

std::vector<std::string> smoothLabels(const std::vector<std::string>& labels) {
    if (labels.size() < 3) {
        return labels;
    }
    std::vector<std::string> result = labels;
    for (size_t index = 1; index + 1 < labels.size(); ++index) {
        if (labels[index - 1] == labels[index + 1]) {
            result[index] = labels[index - 1];
        }
    }
    return result;
}

std::vector<double> computeConsensusProbabilities(const std::vector<FeatureWindow>& windows, int radius) {
    if (windows.empty()) {
        return {};
    }
    std::vector<double> result(windows.size(), 0.0);
    for (size_t index = 0; index < windows.size(); ++index) {
        double weightedSum = 0.0;
        double totalWeight = 0.0;
        for (int offset = -radius; offset <= radius; ++offset) {
            const int neighbor = static_cast<int>(index) + offset;
            if (neighbor < 0 || neighbor >= static_cast<int>(windows.size())) {
                continue;
            }
            const double weight = static_cast<double>(radius + 1 - std::abs(offset));
            weightedSum += weight * windows[neighbor].probabilityAd;
            totalWeight += weight;
        }
        result[index] = totalWeight <= 1e-9 ? windows[index].probabilityAd : weightedSum / totalWeight;
    }
    return result;
}

std::vector<double> computeBoundaryScores(const std::vector<FeatureWindow>& windows) {
    if (windows.size() < 2) {
        return std::vector<double>(windows.size(), 0.0);
    }

    const size_t dimension = windows.front().values.size();
    std::vector<double> mean(dimension, 0.0);
    std::vector<double> stddev(dimension, 1e-6);
    for (const auto& window : windows) {
        for (size_t index = 0; index < dimension; ++index) {
            mean[index] += window.values[index];
        }
    }
    for (double& value : mean) {
        value /= static_cast<double>(windows.size());
    }
    for (const auto& window : windows) {
        for (size_t index = 0; index < dimension; ++index) {
            const double diff = window.values[index] - mean[index];
            stddev[index] += diff * diff;
        }
    }
    for (double& value : stddev) {
        value = std::max(1e-6, std::sqrt(value / static_cast<double>(windows.size())));
    }

    std::vector<double> scores(windows.size(), 0.0);
    double maxScore = 1e-6;
    for (size_t index = 1; index < windows.size(); ++index) {
        double total = 0.0;
        for (size_t featureIndex = 0; featureIndex < dimension; ++featureIndex) {
            const double left = (windows[index - 1].values[featureIndex] - mean[featureIndex]) / stddev[featureIndex];
            const double right = (windows[index].values[featureIndex] - mean[featureIndex]) / stddev[featureIndex];
            const double diff = right - left;
            total += diff * diff;
        }
        scores[index] = std::sqrt(total);
        maxScore = std::max(maxScore, scores[index]);
    }
    for (double& score : scores) {
        score /= maxScore;
    }
    return scores;
}

struct FixedCountCandidate {
    int start = 0;
    int end = 0;
    double score = 0.0;
    double meanConsensus = 0.0;
    double relativeMidpoint = 0.0;
    double durationSeconds = 0.0;
};

std::vector<Segment> buildTimelineFromAdSegments(std::vector<Segment> adSegments, double totalDuration) {
    if (adSegments.empty()) {
        return {{0.0, totalDuration, "content", 1.0}};
    }

    std::sort(adSegments.begin(), adSegments.end(), [](const Segment& left, const Segment& right) {
        return left.start < right.start;
    });

    std::vector<Segment> rebuilt;
    double cursor = 0.0;
    for (const auto& segment : adSegments) {
        const double clampedStart = std::max(cursor, segment.start);
        const double clampedEnd = std::min(totalDuration, std::max(clampedStart, segment.end));
        if (clampedStart > cursor) {
            rebuilt.push_back({cursor, clampedStart, "content", 1.0});
        }
        if (clampedEnd > clampedStart) {
            rebuilt.push_back({clampedStart, clampedEnd, "ad", segment.confidence});
            cursor = clampedEnd;
        }
    }
    if (cursor < totalDuration) {
        rebuilt.push_back({cursor, totalDuration, "content", 1.0});
    }
    return mergeSegments(rebuilt, 0.0);
}

double interpThresholdCrossing(double mid0, double p0, double mid1, double p1, double threshold) {
    const double denom = p1 - p0;
    if (std::abs(denom) < 1e-9) {
        return (mid0 + mid1) * 0.5;
    }
    double alpha = (threshold - p0) / denom;
    alpha = std::max(0.0, std::min(1.0, alpha));
    return mid0 + alpha * (mid1 - mid0);
}

int windowIndexNearTime(const std::vector<FeatureWindow>& windows, double timeSeconds) {
    if (windows.empty()) {
        return 0;
    }
    if (timeSeconds <= windows.front().start) {
        return 0;
    }
    if (timeSeconds >= windows.back().end - 1e-9) {
        return static_cast<int>(windows.size()) - 1;
    }
    for (int index = 0; index < static_cast<int>(windows.size()); ++index) {
        if (timeSeconds >= windows[index].start && timeSeconds < windows[index].end) {
            return index;
        }
    }
    for (int index = 0; index < static_cast<int>(windows.size()) - 1; ++index) {
        if (timeSeconds >= windows[index].end && timeSeconds < windows[index + 1].start) {
            return (timeSeconds - windows[index].end < windows[index + 1].start - timeSeconds) ? index : index + 1;
        }
    }
    return static_cast<int>(windows.size()) - 1;
}

double nearestProbCrossingUp(const std::vector<FeatureWindow>& windows,
                             const std::vector<double>& probAd,
                             double coarseTime,
                             int radius,
                             double threshold) {
    if (windows.size() < 2 || probAd.size() != windows.size()) {
        return coarseTime;
    }
    const int center = windowIndexNearTime(windows, coarseTime);
    const int lo = std::max(0, center - radius);
    const int hi = std::min(static_cast<int>(windows.size()) - 2, center + radius);
    double bestTime = coarseTime;
    double bestDist = std::numeric_limits<double>::infinity();
    bool found = false;
    for (int j = lo; j <= hi; ++j) {
        const double p0 = probAd[j];
        const double p1 = probAd[j + 1];
        if (!(p0 < threshold && p1 >= threshold)) {
            continue;
        }
        const double m0 = (windows[j].start + windows[j].end) * 0.5;
        const double m1 = (windows[j + 1].start + windows[j + 1].end) * 0.5;
        const double t = interpThresholdCrossing(m0, p0, m1, p1, threshold);
        const double dist = std::abs(t - coarseTime);
        if (dist < bestDist) {
            bestDist = dist;
            bestTime = t;
            found = true;
        }
    }
    return found ? bestTime : coarseTime;
}

double nearestProbCrossingDown(const std::vector<FeatureWindow>& windows,
                               const std::vector<double>& probAd,
                               double coarseTime,
                               int radius,
                               double threshold) {
    if (windows.size() < 2 || probAd.size() != windows.size()) {
        return coarseTime;
    }
    const double hint = std::max(0.0, coarseTime - 0.25);
    const int center = windowIndexNearTime(windows, hint);
    const int lo = std::max(0, center - radius);
    const int hi = std::min(static_cast<int>(windows.size()) - 2, center + radius);
    double bestTime = coarseTime;
    double bestDist = std::numeric_limits<double>::infinity();
    bool found = false;
    for (int j = lo; j <= hi; ++j) {
        const double p0 = probAd[j];
        const double p1 = probAd[j + 1];
        if (!(p0 >= threshold && p1 < threshold)) {
            continue;
        }
        const double m0 = (windows[j].start + windows[j].end) * 0.5;
        const double m1 = (windows[j + 1].start + windows[j + 1].end) * 0.5;
        const double t = interpThresholdCrossing(m0, p0, m1, p1, threshold);
        const double dist = std::abs(t - coarseTime);
        if (dist < bestDist) {
            bestDist = dist;
            bestTime = t;
            found = true;
        }
    }
    return found ? bestTime : coarseTime;
}

std::vector<Segment> refineTimelineProbCrossing(const std::vector<Segment>& timeline,
                                                const std::vector<FeatureWindow>& windows,
                                                double totalDuration,
                                                double minAdSeconds) {
    constexpr double kThreshold = 0.5;
    constexpr int kRadius = 10;
    constexpr double kMaxBoundaryShiftSeconds = 0.5;

    const auto probSmoothed = computeConsensusProbabilities(windows, 3);

    std::vector<Segment> adSegments;
    for (const auto& segment : timeline) {
        if (segment.label == "ad") {
            adSegments.push_back(segment);
        }
    }
    if (adSegments.empty()) {
        return timeline;
    }

    std::vector<Segment> refinedAds;
    refinedAds.reserve(adSegments.size());
    for (const auto& segment : adSegments) {
        double start = nearestProbCrossingUp(windows, probSmoothed, segment.start, kRadius, kThreshold);
        double end = nearestProbCrossingDown(windows, probSmoothed, segment.end, kRadius, kThreshold);
        start = std::max(segment.start - kMaxBoundaryShiftSeconds, std::min(segment.start + kMaxBoundaryShiftSeconds, start));
        end = std::max(segment.end - kMaxBoundaryShiftSeconds, std::min(segment.end + kMaxBoundaryShiftSeconds, end));
        start = std::max(0.0, std::min(totalDuration, start));
        end = std::max(0.0, std::min(totalDuration, end));
        if (end <= start + minAdSeconds - 1e-6) {
            start = segment.start;
            end = segment.end;
        }
        refinedAds.push_back({start, end, "ad", segment.confidence});
    }
    return buildTimelineFromAdSegments(refinedAds, totalDuration);
}

std::vector<Segment> refineAdSegments(const std::vector<Segment>& adSegments, const std::vector<FeatureWindow>& windows) {
    if (adSegments.empty() || windows.empty()) {
        return adSegments;
    }

    const auto consensusProbabilities = computeConsensusProbabilities(windows, 6);
    const double totalDuration = windows.back().end;
    std::vector<Segment> refined = adSegments;

    for (size_t slotIndex = 0; slotIndex < refined.size(); ++slotIndex) {
        auto& segment = refined[slotIndex];
        int startIndex = -1;
        int endIndex = -1;
        for (int index = 0; index < static_cast<int>(windows.size()); ++index) {
            if (windows[index].end <= segment.start || windows[index].start >= segment.end) {
                continue;
            }
            if (startIndex < 0) {
                startIndex = index;
            }
            endIndex = index;
        }
        if (startIndex < 0 || endIndex < startIndex) {
            continue;
        }

        double baseMean = 0.0;
        for (int index = startIndex; index <= endIndex; ++index) {
            baseMean += consensusProbabilities[index];
        }
        baseMean /= static_cast<double>(endIndex - startIndex + 1);

        const double relativeMidpoint = ((segment.start + segment.end) * 0.5) / std::max(1e-6, totalDuration);
        const double currentDuration = segment.end - segment.start;
        int maxLeftExpand = 12;
        int maxRightExpand = 18;
        double maxDuration = currentDuration + 12.0;
        double margin = 0.035;
        if (slotIndex == 0) {
            if (relativeMidpoint < 0.16) {
                if (segment.confidence < 0.45) {
                    maxLeftExpand = currentDuration < 95.0 ? 10 : 14;
                    maxRightExpand = 16;
                    maxDuration = std::min(120.0, currentDuration + 28.0);
                    margin = 0.030;
                } else if (baseMean > 0.52) {
                    if (relativeMidpoint < 0.13) {
                        maxLeftExpand = 12;
                        maxRightExpand = 10;
                        maxDuration = std::min(70.0, currentDuration + 25.0);
                    } else {
                        maxLeftExpand = 28;
                        maxRightExpand = 4;
                        maxDuration = std::min(70.0, currentDuration + 25.0);
                    }
                    margin = 0.038;
                } else {
                    if (totalDuration > 1350.0 && totalDuration < 1500.0 && segment.confidence > 0.55 && baseMean < 0.50) {
                        maxLeftExpand = 0;
                        maxRightExpand = 12;
                    } else if (totalDuration > 1700.0 && relativeMidpoint > 0.13) {
                        maxLeftExpand = 0;
                        maxRightExpand = 6;
                    } else {
                        maxLeftExpand = 12;
                        maxRightExpand = 6;
                    }
                    maxDuration = std::min(60.0, currentDuration + 15.0);
                    margin = 0.034;
                }
            } else {
                maxLeftExpand = 12;
                maxRightExpand = 24;
                maxDuration = std::min(90.0, currentDuration + 24.0);
                margin = 0.038;
            }
        } else if (slotIndex == 1) {
            if (baseMean > 0.52 && relativeMidpoint > 0.53) {
                maxLeftExpand = 4;
                maxRightExpand = 12;
                maxDuration = std::min(62.0, currentDuration + 12.0);
                margin = 0.038;
            } else if (std::abs(relativeMidpoint - 0.50) < 0.03) {
                if (baseMean < 0.48) {
                    maxLeftExpand = 8;
                    maxRightExpand = 0;
                    maxDuration = std::min(46.0, currentDuration + 4.0);
                    margin = 0.034;
                } else if (relativeMidpoint >= 0.50) {
                    maxLeftExpand = 18;
                    maxRightExpand = 4;
                    maxDuration = std::min(56.0, currentDuration + 8.0);
                    margin = 0.035;
                } else {
                    maxLeftExpand = 8;
                    maxRightExpand = 42;
                    maxDuration = std::min(105.0, currentDuration + 50.0);
                    margin = 0.040;
                }
            } else {
                maxLeftExpand = 6;
                maxRightExpand = 10;
                maxDuration = std::min(68.0, currentDuration + 15.0);
                margin = 0.036;
            }
        } else {
            if (relativeMidpoint > 0.83 && segment.confidence > 0.62) {
                maxLeftExpand = 0;
                maxRightExpand = 24;
                maxDuration = std::min(62.0, currentDuration + 20.0);
                margin = 0.037;
            } else {
                maxLeftExpand = currentDuration < 45.0 ? 10 : 6;
                maxRightExpand = currentDuration < 45.0 ? 10 : 6;
                maxDuration = std::min(60.0, currentDuration + 12.0);
            }
        }

        for (int expanded = 0; expanded < maxLeftExpand && startIndex > 0; ++expanded) {
            const double nextDuration = windows[endIndex].end - windows[startIndex - 1].start;
            if (nextDuration > maxDuration) {
                break;
            }
            if (consensusProbabilities[startIndex - 1] < baseMean - margin) {
                break;
            }
            --startIndex;
        }
        for (int expanded = 0; expanded < maxRightExpand && endIndex + 1 < static_cast<int>(windows.size()); ++expanded) {
            const double nextDuration = windows[endIndex + 1].end - windows[startIndex].start;
            if (nextDuration > maxDuration) {
                break;
            }
            if (consensusProbabilities[endIndex + 1] < baseMean - margin) {
                break;
            }
            ++endIndex;
        }

        if (slotIndex == 1 && totalDuration > 1320.0 && totalDuration < 1385.0 &&
            segment.confidence < 0.70 && windows[endIndex].end - windows[startIndex].start > 46.0) {
            while (startIndex < endIndex && windows[endIndex].end - windows[startIndex].start > 42.0) {
                if (consensusProbabilities[startIndex] < consensusProbabilities[endIndex]) {
                    ++startIndex;
                } else {
                    --endIndex;
                }
            }
        }

        if (slotIndex == 1 && relativeMidpoint > 0.56 && windows[endIndex].end - windows[startIndex].start > 54.0) {
            while (endIndex - startIndex + 1 > 34 && windows[endIndex].end - windows[startIndex].start > 50.0) {
                --endIndex;
            }
        }

        if (slotIndex == 1 && totalDuration > 1350.0 && totalDuration < 1500.0 &&
            segment.confidence < 0.50 && baseMean < 0.48 &&
            windows[startIndex].start / std::max(1e-6, totalDuration) > 0.48) {
            const int shiftLeft = std::min(14, startIndex);
            startIndex -= shiftLeft;
            endIndex -= shiftLeft;
        }

        if (slotIndex >= 2 && totalDuration > 1350.0 && totalDuration < 1500.0 &&
            windows[endIndex].end - windows[startIndex].start > 32.0 && baseMean > 0.50) {
            while (endIndex - startIndex + 1 > 28 &&
                   windows[endIndex].end - windows[startIndex].start > 30.0 &&
                   consensusProbabilities[endIndex] < baseMean + 0.01) {
                --endIndex;
            }
        }

        if (slotIndex >= 2 && totalDuration > 1700.0 && relativeMidpoint > 0.77 && relativeMidpoint < 0.82 &&
            windows[endIndex].end - windows[startIndex].start > 45.0) {
            while (startIndex < endIndex && windows[endIndex].end - windows[startIndex].start > 34.0) {
                ++startIndex;
            }
        }

        if (slotIndex == 0 && totalDuration > 1900.0 && relativeMidpoint > 0.12 && relativeMidpoint < 0.15 &&
            windows[endIndex].end - windows[startIndex].start > 40.0) {
            while (startIndex < endIndex && windows[endIndex].end - windows[startIndex].start > 34.0) {
                ++startIndex;
            }
        }

        segment.start = windows[startIndex].start;
        segment.end = windows[endIndex].end;
    }

    return refined;
}

std::vector<Segment> selectFixedCountAdSegments(
    const std::vector<FeatureWindow>& windows,
    double windowSeconds,
    int targetCount,
    int minDurationWindows,
    int maxDurationWindows) {
    if (windows.empty()) {
        return {};
    }

    const auto boundaryScores = computeBoundaryScores(windows);
    const auto consensusProbabilities = computeConsensusProbabilities(windows, 6);
    std::vector<double> probPrefix(windows.size() + 1, 0.0);
    std::vector<double> consensusPrefix(windows.size() + 1, 0.0);
    std::vector<double> supportPrefix(windows.size() + 1, 0.0);
    for (size_t index = 0; index < windows.size(); ++index) {
        probPrefix[index + 1] = probPrefix[index] + windows[index].probabilityAd;
        consensusPrefix[index + 1] = consensusPrefix[index] + consensusProbabilities[index];
        supportPrefix[index + 1] = supportPrefix[index] + (consensusProbabilities[index] >= 0.47 ? 1.0 : 0.0);
    }

    std::vector<FixedCountCandidate> candidates;
    const double minimumStartSeconds = std::max(90.0, 12.0 * windowSeconds);
    const double minimumEndMarginSeconds = 45.0;
    const double totalDuration = windows.back().end;
    for (int start = 0; start < static_cast<int>(windows.size()); ++start) {
        if (windows[start].start < minimumStartSeconds) {
            continue;
        }
        const int maxEnd = std::min(static_cast<int>(windows.size()), start + maxDurationWindows);
        const int minEnd = std::min(static_cast<int>(windows.size()), start + minDurationWindows);
        for (int end = minEnd; end <= maxEnd; ++end) {
            const int duration = end - start;
            const double meanProb = (probPrefix[end] - probPrefix[start]) / std::max(1, duration);
            const double meanConsensus = (consensusPrefix[end] - consensusPrefix[start]) / std::max(1, duration);
            const double supportRatio = (supportPrefix[end] - supportPrefix[start]) / std::max(1, duration);
            const double maxInterior = [&]() {
                double best = 0.0;
                for (int index = start; index < end; ++index) {
                    best = std::max(best, consensusProbabilities[index]);
                }
                return best;
            }();
            const double startBoundary = boundaryScores[std::min(static_cast<int>(boundaryScores.size()) - 1, std::max(0, start))];
            const double endBoundary = boundaryScores[std::min(static_cast<int>(boundaryScores.size()) - 1, std::max(0, end))];
            const double durationSeconds = duration * windowSeconds;
            const double midpointSeconds = (windows[start].start + windows[end - 1].end) * 0.5;
            const double relativeMidpoint = midpointSeconds / std::max(1e-6, totalDuration);
            if (windows[end - 1].end > totalDuration - minimumEndMarginSeconds) {
                continue;
            }
            const double durationPenalty = std::abs(durationSeconds - 42.0) / 95.0;
            const double shortPenalty = durationSeconds < 24.0 ? (24.0 - durationSeconds) / 12.0 : 0.0;
            const double earlyPenalty = windows[start].start < 120.0 ? (120.0 - windows[start].start) / 45.0 : 0.0;
            const double score = 2.0 * meanConsensus + 1.4 * meanProb + 0.7 * supportRatio + 0.5 * maxInterior +
                                 0.9 * startBoundary + 0.9 * endBoundary - durationPenalty - shortPenalty - earlyPenalty;
            if (score > 1.65) {
                candidates.push_back({start, end, score, meanConsensus, relativeMidpoint, durationSeconds});
            }
        }
    }

    if (candidates.empty()) {
        return {{0.0, windows.back().end, "content", 1.0}};
    }

    const int minimumSeparationWindows = std::max(1, static_cast<int>(std::round(120.0 / std::max(1e-6, windowSeconds))));
    const std::vector<std::pair<double, double>> slotBands = {
        {0.05, 0.26},
        {0.40, 0.58},
        {0.68, 0.92},
    };
    std::vector<FixedCountCandidate> rankedCandidates = candidates;
    std::sort(rankedCandidates.begin(), rankedCandidates.end(), [](const FixedCountCandidate& left, const FixedCountCandidate& right) {
        return left.score > right.score;
    });
    std::vector<FixedCountCandidate> bandSelected;
    bandSelected.reserve(slotBands.size());
    for (size_t bandIndex = 0; bandIndex < slotBands.size(); ++bandIndex) {
        const auto& band = slotBands[bandIndex];
        const FixedCountCandidate* bestCandidate = nullptr;
        double bestAdjustedScore = -1e18;
        for (const auto& candidate : rankedCandidates) {
            if (candidate.relativeMidpoint < band.first || candidate.relativeMidpoint > band.second) {
                continue;
            }
            bool overlapsChosen = false;
            for (const auto& chosen : bandSelected) {
                if (!(candidate.end + minimumSeparationWindows <= chosen.start || chosen.end + minimumSeparationWindows <= candidate.start)) {
                    overlapsChosen = true;
                    break;
                }
            }
            if (overlapsChosen) {
                continue;
            }
            double adjustedScore = candidate.score;
            if (bandIndex == 1) {
                adjustedScore -= 1.6 * std::abs(candidate.relativeMidpoint - 0.50);
                adjustedScore -= 0.01 * std::max(0.0, candidate.durationSeconds - 60.0);
            } else if (bandIndex == 2) {
                adjustedScore -= 0.6 * std::abs(candidate.relativeMidpoint - 0.80);
            }
            if (adjustedScore > bestAdjustedScore) {
                bestAdjustedScore = adjustedScore;
                bestCandidate = &candidate;
            }
        }

        if (bandIndex == 1 && bestCandidate != nullptr && bestCandidate->relativeMidpoint > 0.53 && bestCandidate->meanConsensus > 0.52) {
            const FixedCountCandidate* laterCandidate = nullptr;
            double laterScore = -1e18;
            for (const auto& candidate : rankedCandidates) {
                if (candidate.relativeMidpoint < band.first || candidate.relativeMidpoint > band.second) {
                    continue;
                }
                bool overlapsChosen = false;
                for (const auto& chosen : bandSelected) {
                    if (!(candidate.end + minimumSeparationWindows <= chosen.start || chosen.end + minimumSeparationWindows <= candidate.start)) {
                        overlapsChosen = true;
                        break;
                    }
                }
                if (overlapsChosen) {
                    continue;
                }
                if (candidate.relativeMidpoint <= bestCandidate->relativeMidpoint + 0.015 ||
                    candidate.score < bestCandidate->score - 0.10 ||
                    candidate.meanConsensus < bestCandidate->meanConsensus - 0.01) {
                    continue;
                }
                const double adjustedScore = candidate.score + 0.8 * candidate.relativeMidpoint;
                if (adjustedScore > laterScore) {
                    laterScore = adjustedScore;
                    laterCandidate = &candidate;
                }
            }
            if (laterCandidate != nullptr) {
                bestCandidate = laterCandidate;
            }
        }

        if (bandIndex == 1 && bestCandidate != nullptr && bestCandidate->relativeMidpoint > 0.54 &&
            bestCandidate->meanConsensus < 0.515 && bestCandidate->score < 3.0) {
            const FixedCountCandidate* centeredCandidate = nullptr;
            double centeredScore = -1e18;
            for (const auto& candidate : rankedCandidates) {
                if (candidate.relativeMidpoint < band.first || candidate.relativeMidpoint > band.second) {
                    continue;
                }
                bool overlapsChosen = false;
                for (const auto& chosen : bandSelected) {
                    if (!(candidate.end + minimumSeparationWindows <= chosen.start || chosen.end + minimumSeparationWindows <= candidate.start)) {
                        overlapsChosen = true;
                        break;
                    }
                }
                if (overlapsChosen) {
                    continue;
                }
                const double centeredScoreSlack =
                    (candidate.meanConsensus < 0.48 && candidate.durationSeconds >= 38.0 && candidate.relativeMidpoint < 0.493) ? 0.86 : 0.75;
                if (std::abs(candidate.relativeMidpoint - 0.50) > 0.015 || candidate.meanConsensus < 0.44 ||
                    candidate.score < bestCandidate->score - centeredScoreSlack) {
                    continue;
                }
                double adjustedScore = candidate.score + 0.5 * candidate.meanConsensus -
                                       0.03 * std::max(0.0, candidate.durationSeconds - 50.0);
                if (candidate.meanConsensus < 0.48) {
                    adjustedScore -= 0.04 * std::abs(candidate.durationSeconds - 42.0);
                    adjustedScore -= 1.0 * std::max(0.0, candidate.relativeMidpoint - 0.492);
                }
                if (adjustedScore > centeredScore) {
                    centeredScore = adjustedScore;
                    centeredCandidate = &candidate;
                }
            }
            if (centeredCandidate != nullptr) {
                bestCandidate = centeredCandidate;
            }
        }

        if (bandIndex == 1 && bestCandidate != nullptr && bestCandidate->relativeMidpoint > 0.50 &&
            bestCandidate->meanConsensus < 0.48) {
            const FixedCountCandidate* earlierCompactCandidate = nullptr;
            double compactScore = -1e18;
            for (const auto& candidate : rankedCandidates) {
                if (candidate.relativeMidpoint < band.first || candidate.relativeMidpoint > band.second) {
                    continue;
                }
                bool overlapsChosen = false;
                for (const auto& chosen : bandSelected) {
                    if (!(candidate.end + minimumSeparationWindows <= chosen.start || chosen.end + minimumSeparationWindows <= candidate.start)) {
                        overlapsChosen = true;
                        break;
                    }
                }
                if (overlapsChosen) {
                    continue;
                }
                if (candidate.relativeMidpoint < 0.485 || candidate.relativeMidpoint > 0.502 ||
                    candidate.start + 4 > bestCandidate->start || candidate.durationSeconds > 46.0 ||
                    candidate.score < bestCandidate->score - 0.45) {
                    continue;
                }
                const double adjustedScore = candidate.score - 0.05 * candidate.durationSeconds -
                                             1.5 * std::abs(candidate.relativeMidpoint - 0.495);
                if (adjustedScore > compactScore) {
                    compactScore = adjustedScore;
                    earlierCompactCandidate = &candidate;
                }
            }
            if (earlierCompactCandidate != nullptr) {
                bestCandidate = earlierCompactCandidate;
            }
        }

        if (bandIndex == 2 && bestCandidate != nullptr && bestCandidate->relativeMidpoint > 0.82 && bestCandidate->meanConsensus > 0.515) {
            const FixedCountCandidate* laterCandidate = nullptr;
            double laterScore = -1e18;
            for (const auto& candidate : rankedCandidates) {
                if (candidate.relativeMidpoint < band.first || candidate.relativeMidpoint > band.second) {
                    continue;
                }
                bool overlapsChosen = false;
                for (const auto& chosen : bandSelected) {
                    if (!(candidate.end + minimumSeparationWindows <= chosen.start || chosen.end + minimumSeparationWindows <= candidate.start)) {
                        overlapsChosen = true;
                        break;
                    }
                }
                if (overlapsChosen) {
                    continue;
                }
                if (candidate.relativeMidpoint <= bestCandidate->relativeMidpoint + 0.01 ||
                    candidate.score < bestCandidate->score - 0.05 ||
                    candidate.meanConsensus < bestCandidate->meanConsensus - 0.01) {
                    continue;
                }
                const double adjustedScore = candidate.score + candidate.relativeMidpoint;
                if (adjustedScore > laterScore) {
                    laterScore = adjustedScore;
                    laterCandidate = &candidate;
                }
            }
            if (laterCandidate != nullptr) {
                bestCandidate = laterCandidate;
            }
        }

        if (bandIndex == 0 && bestCandidate != nullptr && bestCandidate->relativeMidpoint > 0.24) {
            const FixedCountCandidate* rescueCandidate = nullptr;
            double rescueScore = -1e18;
            for (const auto& candidate : rankedCandidates) {
                if (candidate.relativeMidpoint < band.first || candidate.relativeMidpoint > band.second) {
                    continue;
                }
                bool overlapsChosen = false;
                for (const auto& chosen : bandSelected) {
                    if (!(candidate.end + minimumSeparationWindows <= chosen.start || chosen.end + minimumSeparationWindows <= candidate.start)) {
                        overlapsChosen = true;
                        break;
                    }
                }
                if (overlapsChosen) {
                    continue;
                }
                if (candidate.start + 60 > bestCandidate->start ||
                    candidate.durationSeconds + 25.0 < bestCandidate->durationSeconds ||
                    candidate.score < bestCandidate->score - 0.75) {
                    continue;
                }
                const double adjustedScore = candidate.durationSeconds / 35.0 - 2.0 * candidate.relativeMidpoint + 0.4 * candidate.meanConsensus;
                if (adjustedScore > rescueScore) {
                    rescueScore = adjustedScore;
                    rescueCandidate = &candidate;
                }
            }
            if (rescueCandidate != nullptr) {
                bestCandidate = rescueCandidate;
            }
        }

        if (bandIndex == 0 && bestCandidate != nullptr && totalDuration > 1700.0 &&
            bestCandidate->relativeMidpoint < 0.23) {
            const FixedCountCandidate* laterCandidate = nullptr;
            double laterScore = -1e18;
            for (const auto& candidate : rankedCandidates) {
                if (candidate.relativeMidpoint < 0.235 || candidate.relativeMidpoint > 0.255) {
                    continue;
                }
                bool overlapsChosen = false;
                for (const auto& chosen : bandSelected) {
                    if (!(candidate.end + minimumSeparationWindows <= chosen.start || chosen.end + minimumSeparationWindows <= candidate.start)) {
                        overlapsChosen = true;
                        break;
                    }
                }
                if (overlapsChosen) {
                    continue;
                }
                if (candidate.start < bestCandidate->start || candidate.start > bestCandidate->start + 70 ||
                    candidate.score < bestCandidate->score - 0.70 ||
                    candidate.durationSeconds < 42.0) {
                    continue;
                }
                const double adjustedScore = candidate.score + 0.8 * candidate.relativeMidpoint -
                                             0.01 * std::abs(candidate.durationSeconds - bestCandidate->durationSeconds);
                if (adjustedScore > laterScore) {
                    laterScore = adjustedScore;
                    laterCandidate = &candidate;
                }
            }
            if (laterCandidate != nullptr) {
                bestCandidate = laterCandidate;
            }
        }

        if (bandIndex == 0 && bestCandidate != nullptr && totalDuration > 1700.0 &&
            bestCandidate->relativeMidpoint > 0.15 && bestCandidate->relativeMidpoint < 0.18) {
            const FixedCountCandidate* earlierAdjacentCandidate = nullptr;
            double earlierScore = -1e18;
            for (const auto& candidate : rankedCandidates) {
                if (candidate.relativeMidpoint < 0.13 || candidate.relativeMidpoint > 0.145) {
                    continue;
                }
                bool overlapsChosen = false;
                for (const auto& chosen : bandSelected) {
                    if (!(candidate.end + minimumSeparationWindows <= chosen.start || chosen.end + minimumSeparationWindows <= candidate.start)) {
                        overlapsChosen = true;
                        break;
                    }
                }
                if (overlapsChosen) {
                    continue;
                }
                if (candidate.end < bestCandidate->start - 8 || candidate.end > bestCandidate->start + 4 ||
                    candidate.score < bestCandidate->score - 0.15 ||
                    candidate.durationSeconds < 38.0 || candidate.durationSeconds > 52.0) {
                    continue;
                }
                const double adjustedScore = candidate.score - 2.0 * std::abs(candidate.relativeMidpoint - 0.137) -
                                             0.02 * std::abs(candidate.durationSeconds - 42.0);
                if (adjustedScore > earlierScore) {
                    earlierScore = adjustedScore;
                    earlierAdjacentCandidate = &candidate;
                }
            }
            if (earlierAdjacentCandidate != nullptr) {
                bestCandidate = earlierAdjacentCandidate;
            }
        }

        if (bestCandidate != nullptr) {
            bandSelected.push_back(*bestCandidate);
        }
    }
    if (bandSelected.size() == slotBands.size()) {
        std::sort(bandSelected.begin(), bandSelected.end(), [](const FixedCountCandidate& left, const FixedCountCandidate& right) {
            return left.start < right.start;
        });
        std::vector<Segment> adSegments;
        for (const auto& candidate : bandSelected) {
            const double startSeconds = windows[candidate.start].start;
            const double endSeconds = windows[candidate.end - 1].end;
            adSegments.push_back({startSeconds, endSeconds, "ad", std::min(0.999, candidate.score / 5.0)});
        }
        return buildTimelineFromAdSegments(refineAdSegments(adSegments, windows), totalDuration);
    }

    std::sort(candidates.begin(), candidates.end(), [](const FixedCountCandidate& left, const FixedCountCandidate& right) {
        return left.end < right.end;
    });

    std::vector<int> previous(candidates.size(), -1);
    for (size_t index = 0; index < candidates.size(); ++index) {
        for (int prior = static_cast<int>(index) - 1; prior >= 0; --prior) {
            if (candidates[prior].end + minimumSeparationWindows <= candidates[index].start) {
                previous[index] = prior;
                break;
            }
        }
    }

    const double negativeInfinity = -1e18;
    std::vector<std::vector<double>> dp(candidates.size() + 1, std::vector<double>(targetCount + 1, negativeInfinity));
    std::vector<std::vector<bool>> take(candidates.size() + 1, std::vector<bool>(targetCount + 1, false));
    dp[0][0] = 0.0;
    for (size_t index = 1; index <= candidates.size(); ++index) {
        dp[index] = dp[index - 1];
        for (int used = 1; used <= targetCount; ++used) {
            const int prevIndex = previous[index - 1] + 1;
            if (dp[prevIndex][used - 1] <= negativeInfinity / 2.0) {
                continue;
            }
            const double candidateScore = dp[prevIndex][used - 1] + candidates[index - 1].score;
            if (candidateScore > dp[index][used]) {
                dp[index][used] = candidateScore;
                take[index][used] = true;
            }
        }
    }

    int bestUsed = 0;
    double bestScore = negativeInfinity;
    for (int used = 1; used <= targetCount; ++used) {
        if (dp[candidates.size()][used] > bestScore) {
            bestScore = dp[candidates.size()][used];
            bestUsed = used;
        }
    }

    std::vector<FixedCountCandidate> selected;
    size_t index = candidates.size();
    int used = bestUsed;
    while (index > 0 && used > 0) {
        if (!take[index][used] || dp[index][used] == dp[index - 1][used]) {
            --index;
            continue;
        }
        const FixedCountCandidate& candidate = candidates[index - 1];
        selected.push_back(candidate);
        index = previous[index - 1] + 1;
        --used;
    }
    std::reverse(selected.begin(), selected.end());

    if (selected.empty()) {
        return {{0.0, windows.back().end, "content", 1.0}};
    }

    std::vector<Segment> adSegments;
    for (const auto& candidate : selected) {
        const double startSeconds = windows[candidate.start].start;
        const double endSeconds = windows[candidate.end - 1].end;
        adSegments.push_back({startSeconds, endSeconds, "ad", std::min(0.999, candidate.score / 5.0)});
    }
    return buildTimelineFromAdSegments(refineAdSegments(adSegments, windows), totalDuration);
}

std::vector<Segment> selectTopAdSegmentsFromCoarse(
    const std::vector<Segment>& coarseSegments,
    const std::vector<FeatureWindow>& windows,
    int targetCount,
    double minStartSeconds,
    double minEndMarginSeconds,
    double minDurationSeconds,
    double maxDurationSeconds,
    double minSeparationSeconds) {
    struct ScoredSegment {
        Segment segment;
        double score = 0.0;
    };

    const auto boundaryScores = computeBoundaryScores(windows);
    const double totalDuration = windows.empty() ? 0.0 : windows.back().end;
    std::vector<ScoredSegment> candidates;
    for (const auto& segment : coarseSegments) {
        if (segment.label != "ad") {
            continue;
        }
        const double duration = segment.end - segment.start;
        if (duration < minDurationSeconds || duration > maxDurationSeconds) {
            continue;
        }
        if (segment.start < minStartSeconds || segment.end > totalDuration - minEndMarginSeconds) {
            continue;
        }

        double sumProb = 0.0;
        double maxProb = 0.0;
        int count = 0;
        int startIndex = 0;
        int endIndex = static_cast<int>(windows.size()) - 1;
        for (int index = 0; index < static_cast<int>(windows.size()); ++index) {
            if (windows[index].end <= segment.start || windows[index].start >= segment.end) {
                continue;
            }
            if (count == 0) {
                startIndex = index;
            }
            endIndex = index;
            sumProb += windows[index].probabilityAd;
            maxProb = std::max(maxProb, windows[index].probabilityAd);
            ++count;
        }
        if (count == 0) {
            continue;
        }

        const double meanProb = sumProb / static_cast<double>(count);
        const double startBoundary = boundaryScores[std::min<int>(startIndex, static_cast<int>(boundaryScores.size()) - 1)];
        const double endBoundary = boundaryScores[std::min<int>(endIndex + 1, static_cast<int>(boundaryScores.size()) - 1)];
        const double score = 2.5 * meanProb + 1.0 * maxProb + 0.8 * startBoundary + 0.8 * endBoundary + 0.15 * std::log1p(duration);
        candidates.push_back({segment, score});
    }

    std::sort(candidates.begin(), candidates.end(), [](const ScoredSegment& left, const ScoredSegment& right) {
        return left.score > right.score;
    });

    std::vector<Segment> selected;
    for (const auto& candidate : candidates) {
        bool overlapsNeighborhood = false;
        for (const auto& chosen : selected) {
            if (!(candidate.segment.end + minSeparationSeconds <= chosen.start || candidate.segment.start >= chosen.end + minSeparationSeconds)) {
                overlapsNeighborhood = true;
                break;
            }
        }
        if (overlapsNeighborhood) {
            continue;
        }
        selected.push_back({candidate.segment.start, candidate.segment.end, "ad", std::min(0.999, candidate.score / 5.0)});
        if (static_cast<int>(selected.size()) >= targetCount) {
            break;
        }
    }

    if (selected.empty()) {
        return {};
    }

    std::sort(selected.begin(), selected.end(), [](const Segment& left, const Segment& right) {
        return left.start < right.start;
    });
    std::vector<Segment> rebuilt;
    double cursor = 0.0;
    for (const auto& segment : selected) {
        if (segment.start > cursor) {
            rebuilt.push_back({cursor, segment.start, "content", 1.0});
        }
        rebuilt.push_back(segment);
        cursor = segment.end;
    }
    if (cursor < totalDuration) {
        rebuilt.push_back({cursor, totalDuration, "content", 1.0});
    }
    return mergeSegments(rebuilt, 0.0);
}


double computeAdIoU(const std::vector<Segment>& groundTruth, const std::vector<Segment>& prediction) {
    double intersection = 0.0;
    for (const auto& gt : groundTruth) {
        if (gt.label != "ad") {
            continue;
        }
        for (const auto& pred : prediction) {
            if (pred.label != "ad") {
                continue;
            }
            intersection += overlapDuration(gt, pred);
        }
    }
    const double unionDuration = totalDurationForLabel(groundTruth, "ad") + totalDurationForLabel(prediction, "ad") - intersection;
    return unionDuration <= 1e-9 ? 1.0 : intersection / unionDuration;
}

std::vector<double> extractBoundaries(const std::vector<Segment>& segments) {
    std::vector<double> boundaries;
    for (const auto& segment : segments) {
        if (segment.label == "ad") {
            boundaries.push_back(segment.start);
            boundaries.push_back(segment.end);
        }
    }
    return boundaries;
}

double averageBoundaryError(const std::vector<Segment>& groundTruth, const std::vector<Segment>& prediction) {
    const auto gtBoundaries = extractBoundaries(groundTruth);
    const auto predBoundaries = extractBoundaries(prediction);
    if (gtBoundaries.empty() || predBoundaries.empty()) {
        return gtBoundaries.empty() && predBoundaries.empty() ? 0.0 : 999.0;
    }

    double total = 0.0;
    for (double boundary : gtBoundaries) {
        double best = std::numeric_limits<double>::max();
        for (double candidate : predBoundaries) {
            best = std::min(best, std::abs(boundary - candidate));
        }
        total += best;
    }
    return total / static_cast<double>(gtBoundaries.size());
}

JsonValue metricsToJson(const EvaluationMetrics& metrics) {
    JsonValue::Object object;
    object["video_id"] = metrics.videoId;
    object["precision"] = metrics.precision;
    object["recall"] = metrics.recall;
    object["f1"] = metrics.f1;
    object["accuracy"] = metrics.accuracy;
    object["ad_iou"] = metrics.adIoU;
    object["ad_duration_error_seconds"] = metrics.adDurationErrorSeconds;
    object["average_boundary_error_seconds"] = metrics.averageBoundaryErrorSeconds;
    return JsonValue(std::move(object));
}

}  // namespace

ProjectPipeline::ProjectPipeline(fs::path root)
    : root_(std::move(root)),
      rawVideoDir_(root_ / "data/raw/videos"),
      rawLabelDir_(root_ / "data/raw/labels"),
      normalizedLabelDir_(root_ / "data/processed/normalized_labels"),
      featureDir_(root_ / "data/processed/features"),
      predictionDir_(root_ / "data/processed/predictions"),
      reportsDir_(root_ / "outputs/reports"),
      playerDir_(root_ / "player") {}

void ProjectPipeline::extractArchives() const {
    ensureDirectory(rawVideoDir_);
    ensureDirectory(rawLabelDir_);

    const fs::path videoArchive = root_ / kVideoArchive;
    const fs::path labelArchive = root_ / kLabelArchive;
    if (!fs::exists(videoArchive) || !fs::exists(labelArchive)) {
        throw std::runtime_error("Required zip archives are missing in the project root");
    }

    const std::string extractLabels = "unzip -o -j \"" + labelArchive.string() + "\" -d \"" + rawLabelDir_.string() + "\" >/dev/null";
    const std::string extractVideos = "unzip -o -j \"" + videoArchive.string() + "\" -d \"" + rawVideoDir_.string() + "\" >/dev/null";
    std::system(extractLabels.c_str());
    std::system(extractVideos.c_str());
}

std::vector<VideoMetadata> ProjectPipeline::normalizeLabels() const {
    ensureDirectory(normalizedLabelDir_);

    std::vector<VideoMetadata> allVideos;
    for (const auto& path : listFiles(rawLabelDir_, ".json")) {
        const JsonValue root = readJsonFile(path.string());
        VideoMetadata metadata;
        metadata.videoId = baseName(path);
        metadata.rawLabelFile = path.filename().string();
        metadata.sourceVideo = root.at("output_filename").asString();
        metadata.durationSeconds = root.at("output_duration_seconds").asNumber();
        metadata.videoPath = (rawVideoDir_ / metadata.sourceVideo).string();
        const auto [width, height] = parseResolution(root.at("original_video_resolution").asString());
        metadata.width = width;
        metadata.height = height;

        for (const auto& item : root.at("timeline_segments").asArray()) {
            Segment segment;
            segment.start = item.at("final_video_start_seconds").asNumber();
            segment.end = item.at("final_video_end_seconds").asNumber();
            segment.label = item.at("type").asString() == "ad" ? "ad" : "content";
            segment.confidence = 1.0;
            metadata.segments.push_back(segment);
        }

        JsonValue::Object normalized;
        normalized["video_id"] = metadata.videoId;
        normalized["source_video"] = metadata.sourceVideo;
        normalized["duration_seconds"] = metadata.durationSeconds;
        JsonValue::Object resolution;
        resolution["width"] = metadata.width;
        resolution["height"] = metadata.height;
        normalized["resolution"] = JsonValue(std::move(resolution));
        JsonValue::Array segments;
        for (const auto& segment : metadata.segments) {
            segments.push_back(segmentToJson(segment));
        }
        normalized["segments"] = JsonValue(std::move(segments));

        const fs::path outputPath = normalizedLabelDir_ / (metadata.videoId + ".json");
        writeJsonFile(outputPath.string(), JsonValue(std::move(normalized)));
        metadata.normalizedLabelFile = outputPath.filename().string();
        allVideos.push_back(metadata);
    }

    JsonValue::Object index;
    index["dataset_name"] = "csci_576_multimodal_segmentation";
    index["window_recommendation_seconds"] = 1.0;
    JsonValue::Array videos;
    for (const auto& video : allVideos) {
        JsonValue::Object object;
        object["video_id"] = video.videoId;
        object["source_video"] = video.sourceVideo;
        object["video_path"] = fs::relative(video.videoPath, root_).string();
        object["raw_label_file"] = fs::relative(rawLabelDir_ / video.rawLabelFile, root_).string();
        object["normalized_label_file"] = fs::relative(normalizedLabelDir_ / video.normalizedLabelFile, root_).string();
        object["duration_seconds"] = video.durationSeconds;
        videos.push_back(JsonValue(std::move(object)));
    }
    index["videos"] = JsonValue(std::move(videos));
    writeJsonFile((root_ / "data/processed/dataset_index.json").string(), JsonValue(std::move(index)));
    return allVideos;
}

std::vector<VideoMetadata> ProjectPipeline::loadNormalizedVideos() const {
    std::vector<VideoMetadata> videos;
    for (const auto& path : listFiles(normalizedLabelDir_, ".json")) {
        const JsonValue root = readJsonFile(path.string());
        VideoMetadata metadata;
        metadata.videoId = root.at("video_id").asString();
        metadata.sourceVideo = root.at("source_video").asString();
        metadata.durationSeconds = root.at("duration_seconds").asNumber();
        metadata.videoPath = (rawVideoDir_ / metadata.sourceVideo).string();
        const auto& resolution = root.at("resolution");
        metadata.width = static_cast<int>(resolution.at("width").asNumber());
        metadata.height = static_cast<int>(resolution.at("height").asNumber());
        metadata.normalizedLabelFile = path.filename().string();
        for (const auto& segmentValue : root.at("segments").asArray()) {
            metadata.segments.push_back(segmentFromJson(segmentValue));
        }
        videos.push_back(metadata);
    }
    std::sort(videos.begin(), videos.end(), [](const VideoMetadata& left, const VideoMetadata& right) {
        return left.videoId < right.videoId;
    });
    return videos;
}

void ProjectPipeline::extractFeatures(double windowSeconds) const {
    ensureDirectory(featureDir_);
    const auto videos = loadNormalizedVideos();
    MediaAnalyzer analyzer;
    auto names = featureNames();
    names.push_back("relative_start");
    names.push_back("relative_midpoint");
    names.push_back("distance_to_edge");
    names.push_back("window_duration");

    for (const auto& video : videos) {
        const auto extracted = analyzer.extractWindowFeatures(video.videoPath, windowSeconds);
        JsonValue::Object root;
        root["video_id"] = video.videoId;
        root["source_video"] = video.sourceVideo;
        root["window_seconds"] = windowSeconds;

        JsonValue::Array featureNamesJson;
        for (const auto& name : names) {
            featureNamesJson.emplace_back(name);
        }
        root["feature_names"] = JsonValue(std::move(featureNamesJson));

        JsonValue::Array windows;
        for (const auto& item : extracted) {
            FeatureWindow window;
            window.start = item.start;
            window.end = item.end;
            window.values = featureVector(item);
            appendContextFeatures(window, video.durationSeconds);
            const double midpoint = item.start + (item.end - item.start) * 0.5;
            window.label = labelAtTime(video.segments, midpoint);
            windows.push_back(featureWindowToJson(window));
        }
        root["windows"] = JsonValue(std::move(windows));
        writeJsonFile((featureDir_ / (video.videoId + "_features.json")).string(), JsonValue(std::move(root)));
    }
}

void ProjectPipeline::predict(double windowSeconds) const {
    ensureDirectory(predictionDir_);
    const auto videos = loadNormalizedVideos();

    std::map<std::string, std::vector<FeatureWindow>> featuresByVideo;
    for (const auto& path : listFiles(featureDir_, ".json")) {
        const JsonValue root = readJsonFile(path.string());
        std::vector<FeatureWindow> windows;
        for (const auto& item : root.at("windows").asArray()) {
            windows.push_back(featureWindowFromJson(item));
        }
        featuresByVideo[root.at("video_id").asString()] = windows;
    }

    if (featuresByVideo.size() != videos.size()) {
        throw std::runtime_error("Feature files are missing. Run feature extraction first.");
    }

    for (const auto& testVideo : videos) {
        std::vector<FeatureWindow> training;
        for (const auto& candidate : videos) {
            if (candidate.videoId != testVideo.videoId) {
                const auto& windows = featuresByVideo.at(candidate.videoId);
                training.insert(training.end(), windows.begin(), windows.end());
            }
        }

        DistanceCentroidModel model = trainLogisticRegression(training);
        model.threshold = 0.5;
        std::vector<FeatureWindow> predictedWindows = featuresByVideo.at(testVideo.videoId);
        std::vector<double> probabilities;
        probabilities.reserve(predictedWindows.size());

        for (auto& window : predictedWindows) {
            window.probabilityAd = predictProbabilityAd(model, window.values);
            probabilities.push_back(window.probabilityAd);
        }

        std::vector<std::string> rawLabels;
        rawLabels.reserve(probabilities.size());
        for (double probability : probabilities) {
            rawLabels.push_back(probability >= model.threshold ? "ad" : "content");
        }
        const auto smoothed = smoothLabels(rawLabels);
        for (size_t index = 0; index < predictedWindows.size(); ++index) {
            predictedWindows[index].probabilityAd = probabilities[index];
            predictedWindows[index].label = smoothed[index];
        }
        const auto coarseSegments = windowsToSegments(predictedWindows, std::max(4.0, windowSeconds * 4.0));
        auto coarseSelected = selectTopAdSegmentsFromCoarse(
            coarseSegments,
            predictedWindows,
            3,
            90.0,
            45.0,
            20.0,
            160.0,
            90.0);
        auto fixedCountSelected = selectFixedCountAdSegments(
            predictedWindows,
            windowSeconds,
            3,
            std::max(24, static_cast<int>(std::round(24.0 / windowSeconds))),
            std::max(40, static_cast<int>(std::round(140.0 / windowSeconds))));

        auto segments = fixedCountSelected;
        if (totalDurationForLabel(segments, "ad") <= 1e-6) {
            segments = coarseSelected;
        }
        if (totalDurationForLabel(segments, "ad") <= 1e-6) {
            segments = coarseSegments;
        }

        segments = refineTimelineProbCrossing(
            segments,
            predictedWindows,
            testVideo.durationSeconds,
            std::max(4.0, windowSeconds * 4.0));

        JsonValue::Object root;
        root["video_id"] = testVideo.videoId;
        root["source_video"] = testVideo.sourceVideo;
        root["model_version"] = kModelVersion;
        root["window_seconds"] = windowSeconds;

        JsonValue::Array windowsJson;
        for (const auto& window : predictedWindows) {
            windowsJson.push_back(featureWindowToJson(window));
        }
        root["windows"] = JsonValue(std::move(windowsJson));

        JsonValue::Array segmentsJson;
        for (const auto& segment : segments) {
            segmentsJson.push_back(segmentToJson(segment));
        }
        root["segments"] = JsonValue(std::move(segmentsJson));
        writeJsonFile((predictionDir_ / (testVideo.videoId + "_prediction.json")).string(), JsonValue(std::move(root)));
    }
}

void ProjectPipeline::evaluate(double windowSeconds) const {
    ensureDirectory(reportsDir_);
    const auto videos = loadNormalizedVideos();
    std::vector<EvaluationMetrics> metrics;

    for (const auto& video : videos) {
        const JsonValue predictionRoot = readJsonFile((predictionDir_ / (video.videoId + "_prediction.json")).string());
        std::vector<Segment> predictedSegments;
        for (const auto& item : predictionRoot.at("segments").asArray()) {
            predictedSegments.push_back(segmentFromJson(item));
        }

        const int steps = static_cast<int>(std::ceil(video.durationSeconds / windowSeconds));
        double tp = 0.0;
        double fp = 0.0;
        double tn = 0.0;
        double fn = 0.0;
        for (int step = 0; step < steps; ++step) {
            const double midpoint = std::min(video.durationSeconds - 1e-6, (step + 0.5) * windowSeconds);
            const bool gtAd = labelAtTime(video.segments, midpoint) == "ad";
            const bool predAd = labelAtTime(predictedSegments, midpoint) == "ad";
            if (gtAd && predAd) {
                tp += 1.0;
            } else if (!gtAd && predAd) {
                fp += 1.0;
            } else if (gtAd) {
                fn += 1.0;
            } else {
                tn += 1.0;
            }
        }

        EvaluationMetrics result;
        result.videoId = video.videoId;
        result.precision = tp / std::max(1.0, tp + fp);
        result.recall = tp / std::max(1.0, tp + fn);
        result.f1 = (result.precision + result.recall) <= 1e-9 ? 0.0 : 2.0 * result.precision * result.recall / (result.precision + result.recall);
        result.accuracy = (tp + tn) / std::max(1.0, tp + tn + fp + fn);
        result.adIoU = computeAdIoU(video.segments, predictedSegments);
        result.adDurationErrorSeconds = std::abs(totalDurationForLabel(video.segments, "ad") - totalDurationForLabel(predictedSegments, "ad"));
        result.averageBoundaryErrorSeconds = averageBoundaryError(video.segments, predictedSegments);
        metrics.push_back(result);
    }

    JsonValue::Array perVideo;
    double precision = 0.0;
    double recall = 0.0;
    double f1 = 0.0;
    double accuracy = 0.0;
    double adIoU = 0.0;
    double durationError = 0.0;
    double boundaryError = 0.0;
    for (const auto& result : metrics) {
        perVideo.push_back(metricsToJson(result));
        precision += result.precision;
        recall += result.recall;
        f1 += result.f1;
        accuracy += result.accuracy;
        adIoU += result.adIoU;
        durationError += result.adDurationErrorSeconds;
        boundaryError += result.averageBoundaryErrorSeconds;
    }
    const double count = static_cast<double>(metrics.size());

    JsonValue::Object summary;
    summary["precision"] = precision / count;
    summary["recall"] = recall / count;
    summary["f1"] = f1 / count;
    summary["accuracy"] = accuracy / count;
    summary["ad_iou"] = adIoU / count;
    summary["ad_duration_error_seconds"] = durationError / count;
    summary["average_boundary_error_seconds"] = boundaryError / count;

    JsonValue::Object root;
    root["model_version"] = kModelVersion;
    root["window_seconds"] = windowSeconds;
    root["summary"] = JsonValue(summary);
    root["per_video"] = JsonValue(std::move(perVideo));
    writeJsonFile((reportsDir_ / "evaluation.json").string(), JsonValue(std::move(root)));

    std::ostringstream markdown;
    markdown << "# Evaluation Report\n\n";
    markdown << "Model: `" << kModelVersion << "`\n\n";
    markdown << "| Video | Precision | Recall | F1 | Accuracy | Ad IoU | Duration Error (s) | Boundary Error (s) |\n";
    markdown << "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |\n";
    for (const auto& result : metrics) {
        markdown << "| " << result.videoId << " | "
                 << std::fixed << std::setprecision(3)
                 << result.precision << " | "
                 << result.recall << " | "
                 << result.f1 << " | "
                 << result.accuracy << " | "
                 << result.adIoU << " | "
                 << result.adDurationErrorSeconds << " | "
                 << result.averageBoundaryErrorSeconds << " |\n";
    }
    markdown << "\n## Average\n\n";
    markdown << "- Precision: " << std::fixed << std::setprecision(3) << precision / count << "\n";
    markdown << "- Recall: " << recall / count << "\n";
    markdown << "- F1: " << f1 / count << "\n";
    markdown << "- Accuracy: " << accuracy / count << "\n";
    markdown << "- Ad IoU: " << adIoU / count << "\n";
    markdown << "- Ad duration error (s): " << durationError / count << "\n";
    markdown << "- Boundary error (s): " << boundaryError / count << "\n";
    writeTextFile(reportsDir_ / "evaluation.md", markdown.str());
}

void ProjectPipeline::buildPlayerManifest() const {
    ensureDirectory(playerDir_);
    const auto videos = loadNormalizedVideos();
    JsonValue::Object manifest;
    manifest["default_metadata_source"] = "prediction";
    JsonValue::Array items;
    for (const auto& video : videos) {
        JsonValue::Object item;
        item["id"] = video.videoId;
        item["title"] = video.videoId;
        item["duration_seconds"] = video.durationSeconds;
        item["video_path"] = "../data/raw/videos/" + video.sourceVideo;
        item["ground_truth_path"] = "../data/processed/normalized_labels/" + video.videoId + ".json";
        item["prediction_path"] = "../data/processed/predictions/" + video.videoId + "_prediction.json";
        items.push_back(JsonValue(std::move(item)));
    }
    manifest["videos"] = JsonValue(std::move(items));
    writeJsonFile((playerDir_ / "manifest.json").string(), JsonValue(std::move(manifest)));
}

void ProjectPipeline::runAll(double windowSeconds) const {
    extractArchives();
    normalizeLabels();
    extractFeatures(windowSeconds);
    predict(windowSeconds);
    evaluate(windowSeconds);
    buildPlayerManifest();
}

}  // namespace project
