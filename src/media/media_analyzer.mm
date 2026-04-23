#import <AVFoundation/AVFoundation.h>
#import <CoreGraphics/CoreGraphics.h>

#include "media/media_analyzer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <vector>

namespace project {

namespace {

struct AudioAccumulator {
    double sumSquares = 0.0;
    double sumAbsolute = 0.0;
    double peak = 0.0;
    double minimum = std::numeric_limits<double>::max();
    double zeroCrossings = 0.0;
    double sampleCount = 0.0;
    double silentSamples = 0.0;
    float previous = 0.0f;
    bool hasPrevious = false;
    std::vector<double> spectralSamples;
};

struct GrayFrame {
    std::vector<double> values;
    size_t width = 0;
    size_t height = 0;
    std::array<double, 16> histogram{};
};

constexpr size_t kHistogramBins = 16;
constexpr size_t kFramesPerWindow = 3;
constexpr size_t kMaxSpectralSamples = 256;
constexpr double kShotChangeThreshold = 0.18;

AVAsset* openAsset(const std::string& videoPath) {
    NSString* path = [NSString stringWithUTF8String:videoPath.c_str()];
    NSURL* url = [NSURL fileURLWithPath:path];
    return [AVURLAsset URLAssetWithURL:url options:nil];
}

AVAssetTrack* firstTrack(AVAsset* asset, AVMediaType type) {
    NSArray<AVAssetTrack*>* tracks = [asset tracksWithMediaType:type];
    if (tracks.count == 0) {
        return nil;
    }
    return tracks.firstObject;
}

GrayFrame makeGrayFrame(CGImageRef image) {
    const size_t width = CGImageGetWidth(image);
    const size_t height = CGImageGetHeight(image);
    if (width == 0 || height == 0) {
        return {};
    }

    std::vector<uint8_t> rgba(width * height * 4, 0);
    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(
        rgba.data(),
        width,
        height,
        8,
        width * 4,
        colorSpace,
        kCGImageAlphaPremultipliedLast | kCGBitmapByteOrderDefault);
    CGColorSpaceRelease(colorSpace);
    if (context == nullptr) {
        throw std::runtime_error("Unable to create bitmap context");
    }

    CGContextDrawImage(context, CGRectMake(0, 0, static_cast<CGFloat>(width), static_cast<CGFloat>(height)), image);
    CGContextRelease(context);

    GrayFrame frame;
    frame.width = width;
    frame.height = height;
    frame.values.resize(width * height);
    for (size_t index = 0; index < width * height; ++index) {
        const double r = rgba[index * 4 + 0] / 255.0;
        const double g = rgba[index * 4 + 1] / 255.0;
        const double b = rgba[index * 4 + 2] / 255.0;
        const double value = 0.299 * r + 0.587 * g + 0.114 * b;
        frame.values[index] = value;
        const size_t bin = std::min(kHistogramBins - 1, static_cast<size_t>(value * (kHistogramBins - 1)));
        frame.histogram[bin] += 1.0;
    }
    const double count = static_cast<double>(width * height);
    if (count > 0.0) {
        for (double& value : frame.histogram) {
            value /= count;
        }
    }
    return frame;
}

double frameDifference(const GrayFrame& left, const GrayFrame& right) {
    if (left.values.size() != right.values.size() || left.values.empty()) {
        return 0.0;
    }
    double total = 0.0;
    for (size_t index = 0; index < left.values.size(); ++index) {
        total += std::abs(left.values[index] - right.values[index]);
    }
    return total / static_cast<double>(left.values.size());
}

double histogramDifference(const GrayFrame& left, const GrayFrame& right) {
    double total = 0.0;
    for (size_t index = 0; index < kHistogramBins; ++index) {
        total += std::abs(left.histogram[index] - right.histogram[index]);
    }
    return total * 0.5;
}

MediaWindowFeature computeVisualFeatures(CGImageRef image, const GrayFrame* previousFrame, double start, double end) {
    const size_t width = CGImageGetWidth(image);
    const size_t height = CGImageGetHeight(image);
    MediaWindowFeature feature;
    feature.start = start;
    feature.end = end;

    std::vector<uint8_t> rgba(width * height * 4, 0);
    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(
        rgba.data(),
        width,
        height,
        8,
        width * 4,
        colorSpace,
        kCGImageAlphaPremultipliedLast | kCGBitmapByteOrderDefault);
    CGColorSpaceRelease(colorSpace);
    if (context == nullptr) {
        throw std::runtime_error("Unable to create bitmap context");
    }
    CGContextDrawImage(context, CGRectMake(0, 0, static_cast<CGFloat>(width), static_cast<CGFloat>(height)), image);
    CGContextRelease(context);

    std::vector<double> gray(width * height, 0.0);
    double brightnessSum = 0.0;
    double brightnessSquareSum = 0.0;
    double rgMean = 0.0;
    double ybMean = 0.0;

    for (size_t index = 0; index < width * height; ++index) {
        const double r = rgba[index * 4 + 0] / 255.0;
        const double g = rgba[index * 4 + 1] / 255.0;
        const double b = rgba[index * 4 + 2] / 255.0;
        const double value = 0.299 * r + 0.587 * g + 0.114 * b;
        gray[index] = value;
        brightnessSum += value;
        brightnessSquareSum += value * value;
        rgMean += std::abs(r - g);
        ybMean += std::abs(0.5 * (r + g) - b);
    }

    const double count = static_cast<double>(width * height);
    feature.brightnessMean = brightnessSum / count;
    const double variance = std::max(0.0, brightnessSquareSum / count - feature.brightnessMean * feature.brightnessMean);
    feature.brightnessStd = std::sqrt(variance);
    feature.colorfulness = 0.5 * (rgMean / count + ybMean / count);

    double edges = 0.0;
    for (size_t y = 1; y + 1 < height; ++y) {
        for (size_t x = 1; x + 1 < width; ++x) {
            const size_t index = y * width + x;
            const double gx = gray[index + 1] - gray[index - 1];
            const double gy = gray[index + width] - gray[index - width];
            const double magnitude = std::sqrt(gx * gx + gy * gy);
            if (magnitude > 0.12) {
                edges += 1.0;
            }
        }
    }
    feature.edgeDensity = edges / count;

    if (previousFrame != nullptr && previousFrame->values.size() == gray.size()) {
        double diff = 0.0;
        for (size_t index = 0; index < gray.size(); ++index) {
            diff += std::abs(gray[index] - previousFrame->values[index]);
        }
        feature.motion = diff / count;
    }

    return feature;
}

void finalizeSpectrum(double sampleRate, AudioAccumulator& accumulator, MediaWindowFeature& window) {
    if (accumulator.spectralSamples.size() < 16) {
        return;
    }
    const size_t sampleCount = accumulator.spectralSamples.size();
    const size_t binCount = sampleCount / 2;
    if (binCount == 0) {
        return;
    }

    std::vector<double> magnitudes(binCount, 0.0);
    double totalMagnitude = 0.0;
    for (size_t k = 0; k < binCount; ++k) {
        double real = 0.0;
        double imaginary = 0.0;
        for (size_t n = 0; n < sampleCount; ++n) {
            const double angle = 2.0 * M_PI * static_cast<double>(k) * static_cast<double>(n) / static_cast<double>(sampleCount);
            real += accumulator.spectralSamples[n] * std::cos(angle);
            imaginary -= accumulator.spectralSamples[n] * std::sin(angle);
        }
        const double magnitude = std::sqrt(real * real + imaginary * imaginary);
        magnitudes[k] = magnitude;
        totalMagnitude += magnitude;
    }
    if (totalMagnitude <= 1e-9) {
        return;
    }

    const double nyquist = sampleRate * 0.5;
    double centroid = 0.0;
    for (size_t k = 0; k < binCount; ++k) {
        const double frequency = nyquist * static_cast<double>(k) / static_cast<double>(binCount);
        centroid += frequency * magnitudes[k];
    }
    centroid /= totalMagnitude;

    double bandwidth = 0.0;
    double cumulative = 0.0;
    double rolloff = nyquist;
    for (size_t k = 0; k < binCount; ++k) {
        const double frequency = nyquist * static_cast<double>(k) / static_cast<double>(binCount);
        const double diff = frequency - centroid;
        bandwidth += diff * diff * magnitudes[k];
        cumulative += magnitudes[k];
        if (cumulative / totalMagnitude >= 0.85 && rolloff == nyquist) {
            rolloff = frequency;
        }
    }

    window.spectralCentroid = centroid / std::max(1.0, nyquist);
    window.spectralBandwidth = std::sqrt(bandwidth / totalMagnitude) / std::max(1.0, nyquist);
    window.spectralRolloff = rolloff / std::max(1.0, nyquist);
}

void extractAudioFeatures(AVAsset* asset, double windowSeconds, std::vector<MediaWindowFeature>& windows) {
    AVAssetTrack* audioTrack = firstTrack(asset, AVMediaTypeAudio);
    if (audioTrack == nil) {
        return;
    }

    NSError* error = nil;
    AVAssetReader* reader = [[AVAssetReader alloc] initWithAsset:asset error:&error];
    if (reader == nil || error != nil) {
        throw std::runtime_error("Unable to create AVAssetReader for audio");
    }

    NSDictionary* settings = @{
        AVFormatIDKey: @(kAudioFormatLinearPCM),
        AVLinearPCMIsFloatKey: @YES,
        AVLinearPCMBitDepthKey: @32,
        AVLinearPCMIsBigEndianKey: @NO,
        AVLinearPCMIsNonInterleaved: @NO,
    };
    AVAssetReaderTrackOutput* output = [[AVAssetReaderTrackOutput alloc] initWithTrack:audioTrack outputSettings:settings];
    output.alwaysCopiesSampleData = NO;
    if (![reader canAddOutput:output]) {
        throw std::runtime_error("Unable to attach audio reader output");
    }
    [reader addOutput:output];
    [reader startReading];

    std::vector<AudioAccumulator> accumulators(windows.size());
    double observedSampleRate = 44100.0;

    while (reader.status == AVAssetReaderStatusReading) {
        CMSampleBufferRef sampleBuffer = [output copyNextSampleBuffer];
        if (sampleBuffer == nil) {
            break;
        }

        CMBlockBufferRef blockBuffer = CMSampleBufferGetDataBuffer(sampleBuffer);
        size_t blockSize = 0;
        char* dataPointer = nullptr;
        CMBlockBufferGetDataPointer(blockBuffer, 0, nullptr, &blockSize, &dataPointer);

        const CMFormatDescriptionRef formatDescription = CMSampleBufferGetFormatDescription(sampleBuffer);
        const AudioStreamBasicDescription* audioDescription = CMAudioFormatDescriptionGetStreamBasicDescription(formatDescription);
        const double sampleRate = audioDescription != nullptr ? audioDescription->mSampleRate : 44100.0;
        observedSampleRate = sampleRate;
        const size_t channelCount = audioDescription != nullptr ? std::max<UInt32>(1, audioDescription->mChannelsPerFrame) : 1;
        const size_t spectralStride = std::max<size_t>(1, static_cast<size_t>(sampleRate / static_cast<double>(kMaxSpectralSamples)));
        const size_t sampleCount = blockSize / sizeof(float);
        float* samples = reinterpret_cast<float*>(dataPointer);
        const double bufferStart = CMTimeGetSeconds(CMSampleBufferGetPresentationTimeStamp(sampleBuffer));

        for (size_t sampleIndex = 0; sampleIndex + channelCount <= sampleCount; sampleIndex += channelCount) {
            double mono = 0.0;
            for (size_t channel = 0; channel < channelCount; ++channel) {
                mono += samples[sampleIndex + channel];
            }
            mono /= static_cast<double>(channelCount);
            const double timeSeconds = bufferStart + (sampleIndex / channelCount) / sampleRate;
            const size_t windowIndex = std::min(
                windows.size() - 1,
                static_cast<size_t>(std::max(0.0, std::floor(timeSeconds / windowSeconds))));

            auto& accumulator = accumulators[windowIndex];
            accumulator.sumSquares += mono * mono;
            accumulator.sumAbsolute += std::abs(mono);
            accumulator.peak = std::max(accumulator.peak, std::abs(mono));
            accumulator.minimum = std::min(accumulator.minimum, mono);
            if (std::abs(mono) < 0.02) {
                accumulator.silentSamples += 1.0;
            }
            if (accumulator.hasPrevious && ((accumulator.previous <= 0.0f && mono > 0.0) || (accumulator.previous >= 0.0f && mono < 0.0))) {
                accumulator.zeroCrossings += 1.0;
            }
            const size_t monoIndex = sampleIndex / channelCount;
            if ((monoIndex % spectralStride) == 0 && accumulator.spectralSamples.size() < kMaxSpectralSamples) {
                accumulator.spectralSamples.push_back(mono);
            }
            accumulator.previous = static_cast<float>(mono);
            accumulator.hasPrevious = true;
            accumulator.sampleCount += 1.0;
        }

        CFRelease(sampleBuffer);
    }

    for (size_t index = 0; index < windows.size(); ++index) {
        const auto& accumulator = accumulators[index];
        if (accumulator.sampleCount <= 0.0) {
            continue;
        }
        windows[index].audioRms = std::sqrt(accumulator.sumSquares / accumulator.sampleCount);
        windows[index].audioAbsMean = accumulator.sumAbsolute / accumulator.sampleCount;
        windows[index].audioPeak = accumulator.peak;
        windows[index].audioZeroCrossRate = accumulator.zeroCrossings / std::max(1.0, accumulator.sampleCount - 1.0);
        windows[index].audioSilenceRatio = accumulator.silentSamples / accumulator.sampleCount;
        windows[index].audioDynamicRange = accumulator.peak - std::min(accumulator.minimum, accumulator.peak);
        finalizeSpectrum(observedSampleRate, accumulators[index], windows[index]);
    }
}

}  // namespace

MediaProbeResult MediaAnalyzer::probe(const std::string& videoPath) const {
    @autoreleasepool {
        AVAsset* asset = openAsset(videoPath);
        AVAssetTrack* videoTrack = firstTrack(asset, AVMediaTypeVideo);
        if (videoTrack == nil) {
            throw std::runtime_error("Video track not found for: " + videoPath);
        }
        MediaProbeResult result;
        result.durationSeconds = CMTimeGetSeconds(asset.duration);
        const CGSize size = videoTrack.naturalSize;
        result.width = static_cast<int>(std::abs(size.width));
        result.height = static_cast<int>(std::abs(size.height));
        result.fps = videoTrack.nominalFrameRate;
        return result;
    }
}

std::vector<MediaWindowFeature> MediaAnalyzer::extractWindowFeatures(const std::string& videoPath, double windowSeconds) const {
    @autoreleasepool {
        AVAsset* asset = openAsset(videoPath);
        AVAssetTrack* videoTrack = firstTrack(asset, AVMediaTypeVideo);
        if (videoTrack == nil) {
            throw std::runtime_error("Video track not found for: " + videoPath);
        }

        const double duration = CMTimeGetSeconds(asset.duration);
        const size_t windowCount = std::max<size_t>(1, static_cast<size_t>(std::ceil(duration / windowSeconds)));
        std::vector<MediaWindowFeature> windows(windowCount);
        for (size_t index = 0; index < windowCount; ++index) {
            windows[index].start = index * windowSeconds;
            windows[index].end = std::min(duration, (index + 1) * windowSeconds);
        }

        AVAssetImageGenerator* generator = [[AVAssetImageGenerator alloc] initWithAsset:asset];
        generator.appliesPreferredTrackTransform = YES;
        generator.maximumSize = CGSizeMake(320.0, 320.0);

        GrayFrame previousFrame;
        bool hasPrevious = false;
        for (size_t index = 0; index < windowCount; ++index) {
            double brightnessMean = 0.0;
            double brightnessStd = 0.0;
            double colorfulness = 0.0;
            double edgeDensity = 0.0;
            double previousFrameMotion = 0.0;
            double intraWindowMotion = 0.0;
            double histogramShift = 0.0;
            double shotChanges = 0.0;
            size_t validFrames = 0;

            GrayFrame lastFrameInWindow;
            bool hasFrameInWindow = false;
            for (size_t frameIndex = 0; frameIndex < kFramesPerWindow; ++frameIndex) {
                const double fraction = (static_cast<double>(frameIndex) + 0.5) / static_cast<double>(kFramesPerWindow);
                const double sampleTime = std::min(duration, windows[index].start + (windows[index].end - windows[index].start) * fraction);
                CMTime requested = CMTimeMakeWithSeconds(sampleTime, 600);
                NSError* error = nil;
                CMTime actual = kCMTimeZero;
                CGImageRef image = [generator copyCGImageAtTime:requested actualTime:&actual error:&error];
                if (image == nullptr || error != nil) {
                    continue;
                }

                MediaWindowFeature visual = computeVisualFeatures(image, hasPrevious ? &previousFrame : nullptr, windows[index].start, windows[index].end);
                GrayFrame currentFrame = makeGrayFrame(image);
                brightnessMean += visual.brightnessMean;
                brightnessStd += visual.brightnessStd;
                colorfulness += visual.colorfulness;
                edgeDensity += visual.edgeDensity;
                previousFrameMotion += visual.motion;

                if (hasFrameInWindow) {
                    const double motion = frameDifference(lastFrameInWindow, currentFrame);
                    const double histDiff = histogramDifference(lastFrameInWindow, currentFrame);
                    intraWindowMotion += motion;
                    histogramShift += histDiff;
                    if (motion > kShotChangeThreshold || histDiff > kShotChangeThreshold) {
                        shotChanges += 1.0;
                    }
                }

                lastFrameInWindow = currentFrame;
                hasFrameInWindow = true;
                previousFrame = currentFrame;
                hasPrevious = true;
                ++validFrames;
                CGImageRelease(image);
            }

            if (validFrames > 0) {
                windows[index].brightnessMean = brightnessMean / static_cast<double>(validFrames);
                windows[index].brightnessStd = brightnessStd / static_cast<double>(validFrames);
                windows[index].colorfulness = colorfulness / static_cast<double>(validFrames);
                windows[index].edgeDensity = edgeDensity / static_cast<double>(validFrames);
                windows[index].motion = previousFrameMotion / static_cast<double>(validFrames);
            }
            if (validFrames > 1) {
                const double pairs = static_cast<double>(validFrames - 1);
                windows[index].intraWindowMotion = intraWindowMotion / pairs;
                windows[index].histogramShift = histogramShift / pairs;
                windows[index].shotChangeRatio = shotChanges / pairs;
            }
        }

        extractAudioFeatures(asset, windowSeconds, windows);
        return windows;
    }
}

std::vector<std::string> featureNames() {
    return {
        "brightness_mean",
        "brightness_std",
        "colorfulness",
        "edge_density",
        "motion",
        "intra_window_motion",
        "histogram_shift",
        "shot_change_ratio",
        "audio_rms",
        "audio_zero_cross_rate",
        "audio_abs_mean",
        "audio_peak",
        "audio_silence_ratio",
        "spectral_centroid",
        "spectral_bandwidth",
        "spectral_rolloff",
        "audio_dynamic_range",
    };
}

std::vector<double> featureVector(const MediaWindowFeature& feature) {
    return {
        feature.brightnessMean,
        feature.brightnessStd,
        feature.colorfulness,
        feature.edgeDensity,
        feature.motion,
        feature.intraWindowMotion,
        feature.histogramShift,
        feature.shotChangeRatio,
        feature.audioRms,
        feature.audioZeroCrossRate,
        feature.audioAbsMean,
        feature.audioPeak,
        feature.audioSilenceRatio,
        feature.spectralCentroid,
        feature.spectralBandwidth,
        feature.spectralRolloff,
        feature.audioDynamicRange,
    };
}

}  // namespace project
