#include "common/utils.h"

#include <array>
#include <cstdio>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace project {

std::string execAndCapture(const std::string& command) {
    std::array<char, 512> buffer{};
    std::string output;
    FILE* pipe = popen(command.c_str(), "r");
    if (pipe == nullptr) {
        throw std::runtime_error("Unable to run command: " + command);
    }
    while (fgets(buffer.data(), static_cast<int>(buffer.size()), pipe) != nullptr) {
        output += buffer.data();
    }
    const int result = pclose(pipe);
    if (result != 0) {
        throw std::runtime_error("Command failed: " + command);
    }
    return output;
}

void ensureDirectory(const fs::path& path) {
    fs::create_directories(path);
}

std::vector<fs::path> listFiles(const fs::path& path, const std::string& extension) {
    std::vector<fs::path> files;
    if (!fs::exists(path)) {
        return files;
    }
    for (const auto& entry : fs::directory_iterator(path)) {
        if (entry.is_regular_file() && entry.path().extension() == extension) {
            files.push_back(entry.path());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

std::string baseName(const fs::path& path) {
    return path.stem().string();
}

std::string formatTime(double seconds) {
    const int totalMilliseconds = static_cast<int>(seconds * 1000.0 + 0.5);
    const int hours = totalMilliseconds / 3600000;
    const int minutes = (totalMilliseconds % 3600000) / 60000;
    const int wholeSeconds = (totalMilliseconds % 60000) / 1000;
    const int millis = totalMilliseconds % 1000;

    std::ostringstream stream;
    stream << std::setfill('0') << std::setw(2) << hours << ':'
           << std::setw(2) << minutes << ':'
           << std::setw(2) << wholeSeconds << '.'
           << std::setw(3) << millis;
    return stream.str();
}

std::string readTextFile(const fs::path& path) {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("Unable to read file: " + path.string());
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    return buffer.str();
}

void writeTextFile(const fs::path& path, const std::string& content) {
    std::ofstream output(path);
    if (!output) {
        throw std::runtime_error("Unable to write file: " + path.string());
    }
    output << content;
}

std::string labelAtTime(const std::vector<Segment>& segments, double timeSeconds) {
    for (const auto& segment : segments) {
        if (timeSeconds >= segment.start && timeSeconds < segment.end) {
            return segment.label;
        }
    }
    if (!segments.empty() && timeSeconds >= segments.back().end) {
        return segments.back().label;
    }
    return "content";
}

std::vector<Segment> mergeSegments(const std::vector<Segment>& rawSegments, double minimumDurationSeconds) {
    if (rawSegments.empty()) {
        return {};
    }

    std::vector<Segment> merged;
    merged.push_back(rawSegments.front());
    for (size_t index = 1; index < rawSegments.size(); ++index) {
        const auto& current = rawSegments[index];
        auto& previous = merged.back();
        if (current.label == previous.label && std::abs(current.start - previous.end) < 1e-6) {
            previous.end = current.end;
            previous.confidence = (previous.confidence + current.confidence) * 0.5;
        } else {
            merged.push_back(current);
        }
    }

    bool changed = true;
    while (changed && merged.size() > 1) {
        changed = false;
        for (size_t index = 0; index < merged.size(); ++index) {
            const double duration = merged[index].end - merged[index].start;
            if (duration >= minimumDurationSeconds) {
                continue;
            }
            const bool hasLeft = index > 0;
            const bool hasRight = index + 1 < merged.size();
            if (!hasLeft && !hasRight) {
                continue;
            }

            if (hasLeft && hasRight && merged[index - 1].label == merged[index + 1].label) {
                merged[index - 1].end = merged[index + 1].end;
                merged.erase(merged.begin() + static_cast<long>(index), merged.begin() + static_cast<long>(index + 2));
            } else if (hasLeft && (!hasRight || (merged[index - 1].end - merged[index - 1].start) >= (merged[index + 1].end - merged[index + 1].start))) {
                merged[index - 1].end = merged[index].end;
                merged.erase(merged.begin() + static_cast<long>(index));
            } else {
                merged[index + 1].start = merged[index].start;
                merged.erase(merged.begin() + static_cast<long>(index));
            }
            changed = true;
            break;
        }
    }

    return merged;
}

double totalDurationForLabel(const std::vector<Segment>& segments, const std::string& label) {
    double total = 0.0;
    for (const auto& segment : segments) {
        if (segment.label == label) {
            total += segment.end - segment.start;
        }
    }
    return total;
}

double overlapDuration(const Segment& a, const Segment& b) {
    return std::max(0.0, std::min(a.end, b.end) - std::max(a.start, b.start));
}

}  // namespace project
