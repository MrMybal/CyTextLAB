#include "cytextlab/udpipe.hpp"

#include <udpipe.h>

#include <fstream>
#include <sstream>
#include <stdexcept>

namespace cytextlab {
namespace upstream = ufal::udpipe;

struct UdpipeAnalyzer::Impl {
    std::string id;
    std::string version;
    std::unique_ptr<upstream::model> model;
};

UdpipeAnalyzer::UdpipeAnalyzer(const std::filesystem::path& file, std::string model_id, std::string model_version) {
    if (model_id.empty() || model_version.empty()) {
        throw std::invalid_argument("UDPipe model ID and version are required");
    }
    std::ifstream input(file, std::ios::binary);
    if (!input) {
        throw std::runtime_error("Could not open the UDPipe model");
    }
    std::unique_ptr<upstream::model> model(upstream::model::load(input));
    if (!model) {
        throw std::invalid_argument("Could not load the UDPipe model");
    }
    impl_ = std::make_unique<Impl>(Impl{std::move(model_id), std::move(model_version), std::move(model)});
}

UdpipeAnalyzer::~UdpipeAnalyzer() = default;

std::string UdpipeAnalyzer::id() const { return impl_->id; }

std::string UdpipeAnalyzer::version() const { return impl_->version; }

LinguisticAnalysis UdpipeAnalyzer::analyze(const Document& document) const {
    const auto default_model = upstream::pipeline::DEFAULT;
    const upstream::pipeline pipeline(impl_->model.get(), "tokenizer=ranges", default_model, default_model, "conllu");
    std::istringstream input(std::string(document.text()));
    std::ostringstream output;
    std::string error;
    if (!pipeline.process(input, output, error)) {
        throw std::runtime_error("UDPipe: " + error);
    }
    return import_conllu(document, std::move(output).str());
}

} // namespace cytextlab
