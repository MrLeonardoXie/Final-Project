#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "common/types.h"

namespace project {

std::string execAndCapture(const std::string& command);
void ensureDirectory(const std::filesystem::path& path);
std::vector<std::filesystem::path> listFiles(const std::filesystem::path& path, const std::string& extension);
std::string baseName(const std::filesystem::path& path);
std::string formatTime(double seconds);
std::string readTextFile(const std::filesystem::path& path);
void writeTextFile(const std::filesystem::path& path, const std::string& content);

std::string labelAtTime(const std::vector<Segment>& segments, double timeSeconds);
std::vector<Segment> mergeSegments(const std::vector<Segment>& rawSegments, double minimumDurationSeconds);
double totalDurationForLabel(const std::vector<Segment>& segments, const std::string& label);
double overlapDuration(const Segment& a, const Segment& b);

}  // namespace project
