
#include "netlib.h"

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    if (argc < 3) {
        std::printf("Usage: %s <url> <output-file> [sha256]\n", argv[0]);
        return 1;
    }

    const std::string url = argv[1];
    const std::string output = argv[2];
    const std::string expectedSha = argc >= 4 ? argv[3] : "";

    netlib::Options options;
    options.timeoutSeconds = 300;
    options.insecure = false;
    options.direct = false;

    std::string error;
    std::printf("Downloading %s\n", url.c_str());
    if (!netlib::downloadFile(url, output, options, &error)) {
        std::printf("Download failed: %s\n", error.c_str());
        return 2;
    }
    std::printf("Saved to %s\n", output.c_str());

    if (!expectedSha.empty()) {
        if (!netlib::sha256FileMatches(output, expectedSha, &error)) {
            std::printf("Checksum failed: %s\n", error.c_str());
            return 3;
        }
        std::printf("SHA-256 matches\n");
    }

    if (netlib::isPeFile(output)) {
        std::printf("File is a valid PE executable\n");
    }

    return 0;
}
