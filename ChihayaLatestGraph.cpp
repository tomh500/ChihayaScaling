#ifdef _WIN32
#include "pch.h"
#include "ChihayaScaling.h"
#else
#include <glib.h>
#endif
#include "ChihayaLatestGraph.h"

#include <nlohmann/json.hpp>
#include <cstdint>
#include <fstream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace chihaya::latestGraph {
namespace {
using Json = nlohmann::json;

struct Tensor {
    std::string name;
    std::vector<int> shape;
};

struct Binding {
    Request identity;
    std::string graph, manifest, weights;
    std::string base, cache, script;
    int trainStep;
    std::vector<Tensor> tensors;
};

void require(bool ok, const char *error) {
    if (!ok) {
        throw std::runtime_error(error);
    }
}

namespace sq {
const char *model(int k) {
    require(k == 1, "SQ requires K1");
    return "FlyHighFG2s";
}
}
namespace lemoe {
const char *model(int k) {
    require(k == 2, "Lemoe requires K2");
    return "FlyHighFG2s";
}
}
namespace yaoxi {
const char *model(int k) {
    require(k == 1, "Yaoxi requires K1");
    return "FlyHighFG2";
}
}
namespace tsuki {
const char *model(int k) {
    require(k == 2, "Tsuki requires K2");
    return "FlyHighFG2";
}
}

const char *candidateModel(const Request &request) {
    require(request.standard == 2147483647, "Chihaya candidate requires Latest");
    if (request.tier == 1) {
        return sq::model(request.k);
    } else if (request.tier == 2) {
        return lemoe::model(request.k);
    } else if (request.tier == 3) {
        return yaoxi::model(request.k);
    } else if (request.tier == 4) {
        return tsuki::model(request.k);
    }
    throw std::runtime_error("Unsupported Chihaya candidate tier");
}

const Binding *registeredCandidate(const Request &) {
    // 导出清单没有档位和实际 K。取得独立训练回执并冻结三份摘要前不得登记。
    return nullptr;
}

std::string digest(std::string_view bytes) {
#ifdef _WIN32
    auto hash = chihaya::sha256(bytes);
    for (char &c : hash) {
        if (c >= 'A' && c <= 'F') {
            c += 'a' - 'A';
        }
    }
    return hash;
#else
    std::unique_ptr<gchar, decltype(&g_free)> raw(g_compute_checksum_for_data(G_CHECKSUM_SHA256,
        reinterpret_cast<const guchar *>(bytes.data()), bytes.size()), g_free);
    require(raw != nullptr, "Chihaya SHA256 unavailable");
    return raw.get();
#endif
}

std::string readChecked(const std::filesystem::path &path, int limit, const std::string &expected) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    std::streamoff length = file.tellg();
    require(length > 0 && length <= limit, "Missing or invalid Chihaya candidate file size");
    std::string bytes(size_t(length), '\0');
    file.seekg(0);
    file.read(bytes.data(), length);
    require(file.good() && file.peek() == std::char_traits<char>::eof() && !file.bad(),
        "Chihaya candidate file changed during read");
    require(expected.size() == 64 && digest(bytes) == expected, "Chihaya candidate SHA256 mismatch");
    return bytes;
}

Json parseDocument(const std::string &bytes) {
    std::vector<std::set<std::string>> names;
    return Json::parse(bytes, [&](int depth, Json::parse_event_t event, Json &value) {
        require(depth <= 64, "Chihaya candidate JSON too deep");
        if (event == Json::parse_event_t::object_start) {
            names.emplace_back();
        } else if (event == Json::parse_event_t::key) {
            require(names.back().insert(value.get<std::string>()).second, "Duplicate Chihaya candidate key");
        } else if (event == Json::parse_event_t::object_end) {
            names.pop_back();
        }
        return true;
    });
}

std::uint64_t number(const Json &value) {
    require(value.is_number_unsigned(), "Expected unsigned Chihaya candidate integer");
    return value.get<std::uint64_t>();
}

void verifyTensors(const Json &manifest, const Binding &binding, size_t bytes) {
    const auto &meta = manifest.at("meta");
    const auto &tensors = manifest.at("tensors");
    require(meta.at("dtype") == "f16" && meta.at("endian") == "little", "Chihaya candidate encoding mismatch");
    require(number(meta.at("bytes_per_elem")) == 2 && bytes % 2 == 0, "Chihaya candidate f16 length mismatch");
    size_t count = bytes / 2;
    require(number(meta.at("n_params")) == count, "Chihaya candidate parameter count mismatch");
    require(tensors.is_object() && tensors.size() == binding.tensors.size(), "Chihaya candidate tensor set mismatch");
    require(number(meta.at("n_tensors")) == tensors.size(), "Chihaya candidate tensor count mismatch");

    // 以已核实的原图张量顺序检查元素偏移，不依赖 JSON 对象的遍历顺序。空形状是一个标量。
    size_t offset = 0;
    for (const auto &expected : binding.tensors) {
        const auto &tensor = tensors.at(expected.name);
        require(tensor.at("dtype") == "f16", "Chihaya candidate tensor dtype mismatch");
        require(number(tensor.at("offset")) == offset, "Chihaya candidate tensor offset mismatch");
        const auto &shape = tensor.at("shape");
        require(shape.is_array() && shape.size() == expected.shape.size(), "Chihaya candidate rank mismatch");
        size_t elements = 1;
        for (size_t i = 0; i < shape.size(); ++i) {
            auto dimension = number(shape[i]);
            require(dimension > 0 && dimension <= count / elements, "Chihaya candidate dimension out of bounds");
            require(int(dimension) == expected.shape[i], "Chihaya candidate shape mismatch");
            elements *= size_t(dimension);
        }
        require(elements <= count - offset, "Chihaya candidate tensor outside weights");
        offset += elements;
    }
    require(offset == count, "Chihaya candidate weights not fully covered");
}

void verifySource(const Json &meta, const Binding &binding) {
    require(binding.trainStep > 0 && number(meta.at("train_step")) == std::uint64_t(binding.trainStep),
        "Chihaya candidate training step mismatch");
    const auto &origin = meta.at("training_provenance");
    require(binding.base.size() == 64 && origin.at("base_sha256") == binding.base, "Chihaya base mismatch");
    require(binding.weights != binding.base, "Untrained Chihaya base weights");
    require(origin.at("graph_sha256") == binding.graph, "Chihaya source graph mismatch");
    require(binding.cache.size() == 64 && origin.at("cache_sha256") == binding.cache, "Chihaya dataset mismatch");
    require(binding.script.size() == 64 && origin.at("script_sha256") == binding.script, "Chihaya trainer mismatch");
}

Candidate loadBound(const std::filesystem::path &directory, const Request &request, const Binding &binding) {
    auto model = candidateModel(request);
    const auto &id = binding.identity;
    require(id.standard == request.standard, "Chihaya candidate standard mismatch");
    require(id.tier == request.tier, "Chihaya candidate tier mismatch");
    require(id.k == request.k, "Chihaya candidate K mismatch");
    if (!request.plus) {
        require(!id.plus, "Expected ordinary Chihaya candidate");
    } else if (request.plus) {
        require(id.plus, "Expected Plus Chihaya candidate");
    }
    require(id.renderer == request.renderer, "Chihaya candidate renderer mismatch");
    require(id.backend == request.backend, "Chihaya candidate backend mismatch");

    Candidate data{request, {}, {}, {}};
    data.graph = readChecked(directory / "graph.json", 1024 * 1024, binding.graph);
    data.manifest = readChecked(directory / "flyhighfg.json", 1024 * 1024, binding.manifest);
    data.weights = readChecked(directory / "flyhighfg.bin", 2 * 1024 * 1024, binding.weights);
    auto graph = parseDocument(data.graph);
    auto manifest = parseDocument(data.manifest);
    const auto &meta = manifest.at("meta");
    require(graph.at("meta").at("model") == model, "Chihaya candidate graph model mismatch");
    require(number(graph.at("meta").at("format_version")) == 2, "Chihaya candidate graph format mismatch");
    require(graph.at("ops").is_array() && !graph.at("ops").empty(), "Empty Chihaya candidate graph");
    require(meta.at("model") == model, "Chihaya candidate manifest model mismatch");
    require(number(meta.at("format_version")) == 2, "Chihaya candidate manifest format mismatch");
    verifySource(meta, binding);
    verifyTensors(manifest, binding, data.weights.size());
    return data;
}
}

Candidate loadCandidate(const std::filesystem::path &directory, const Request &request) {
    candidateModel(request);
    auto binding = registeredCandidate(request);
    require(binding != nullptr, "Unsupported Chihaya candidate: no registered training export");
    return loadBound(directory, request, *binding);
}
}
