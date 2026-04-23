#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

#include "pipeline/project_pipeline.h"

namespace {

void printHelp() {
    std::cout << "Usage: multimedia_segmenter <command> [window_seconds]\n\n"
              << "Commands:\n"
              << "  extract      unzip the provided archives into data/raw\n"
              << "  normalize    convert label JSON into a standard schema\n"
              << "  features     extract multimodal windowed features\n"
              << "  predict      train leave-one-video-out Gaussian model and predict ads\n"
              << "  evaluate     compute metrics and write reports\n"
              << "  manifest     generate player manifest.json\n"
              << "  run-all      execute the full pipeline end to end\n";
}

double parseWindowSeconds(int argc, char** argv) {
    if (argc < 3) {
        return 1.0;
    }
    return std::stod(argv[2]);
}

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2) {
            printHelp();
            return 0;
        }

        const std::string command = argv[1];
        const double windowSeconds = parseWindowSeconds(argc, argv);
        const std::filesystem::path root = std::filesystem::current_path();
        project::ProjectPipeline pipeline(root);

        if (command == "extract") {
            pipeline.extractArchives();
        } else if (command == "normalize") {
            pipeline.normalizeLabels();
            pipeline.buildPlayerManifest();
        } else if (command == "features") {
            pipeline.extractFeatures(windowSeconds);
        } else if (command == "predict") {
            pipeline.predict(windowSeconds);
            pipeline.buildPlayerManifest();
        } else if (command == "evaluate") {
            pipeline.evaluate(windowSeconds);
        } else if (command == "manifest") {
            pipeline.buildPlayerManifest();
        } else if (command == "run-all") {
            pipeline.runAll(windowSeconds);
        } else {
            printHelp();
            return 1;
        }

        std::cout << "Completed command: " << command << std::endl;
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Error: " << error.what() << std::endl;
        return 1;
    }
}
