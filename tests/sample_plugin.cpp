#include "cytextlab/plugin.h"

#include <charconv>
#include <string_view>

namespace {

int32_t CYTEXTLAB_PLUGIN_CALL count_bytes(CyTextLabUtf8V1 text, CyTextLabUtf8V1, CyTextLabUtf8V1 options,
                                        CyTextLabWriteV1 write, void* output) {
    if (std::string_view(options.data, options.size) != "{}") {
        constexpr std::string_view error = "Byte count takes no options";
        write(output, error.data(), error.size());
        return 1;
    }
    char number[32];
    const auto converted = std::to_chars(number, number + sizeof(number), text.size);
    constexpr std::string_view prefix = "{\"utf8_bytes\":";
    return write(output, prefix.data(), prefix.size()) ||
           write(output, number, static_cast<std::size_t>(converted.ptr - number)) || write(output, "}", 1);
}

int32_t CYTEXTLAB_PLUGIN_CALL echo_options(CyTextLabUtf8V1, CyTextLabUtf8V1, CyTextLabUtf8V1 options,
                                         CyTextLabWriteV1 write, void* output) {
    return write(output, options.data, options.size);
}

constexpr CyTextLabToolV1 tools[] = {
    {"sample.utf8-bytes", "UTF-8 byte count", "Counts the document's UTF-8 bytes", count_bytes},
    {"sample.echo-options", "Echo options", "Returns the options JSON", echo_options},
};
constexpr CyTextLabPluginV1 plugin{CYTEXTLAB_PLUGIN_ABI_V1, "sample", "1.0", 2, tools};

} // namespace

extern "C" CYTEXTLAB_PLUGIN_EXPORT const CyTextLabPluginV1* CYTEXTLAB_PLUGIN_CALL cytextlab_plugin_v1() {
    return &plugin;
}
