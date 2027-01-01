#pragma once

#include <filesystem>
#include <string>

namespace chihaya::latestGraph {
struct Request {
    int standard;
    int tier;
    int k;
    bool plus;
    int renderer;
    int backend;
};

struct Candidate {
    Request identity;
    std::string graph;
    std::string manifest;
    std::string weights;
};

Candidate loadCandidate(const std::filesystem::path &directory, const Request &request);
}
