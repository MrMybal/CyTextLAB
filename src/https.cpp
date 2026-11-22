#include "cytextlab/models.hpp"

#include "detail.hpp"

#include <curl/curl.h>

#include <array>
#include <exception>
#include <fstream>
#include <limits>
#include <memory>
#include <stdexcept>

namespace cytextlab {
namespace {

void check(CURLcode status) {
    if (status != CURLE_OK) {
        throw std::runtime_error(std::string("libcurl: ") + curl_easy_strerror(status));
    }
}

struct CurlRuntime {
    CurlRuntime() { check(curl_global_init(CURL_GLOBAL_DEFAULT)); }
    ~CurlRuntime() { curl_global_cleanup(); }
};

struct Download {
    std::ofstream file;
    std::uintmax_t remaining;
};

struct TransferProgress {
    const DownloadProgress& callback;
    std::exception_ptr error;
};

int report_progress(void* data, curl_off_t, curl_off_t received, curl_off_t, curl_off_t) noexcept {
    auto& progress = *static_cast<TransferProgress*>(data);
    try {
        return progress.callback(received > 0 ? static_cast<std::uintmax_t>(received) : 0) ? 0 : 1;
    } catch (...) {
        progress.error = std::current_exception();
        return 1;
    }
}

bool retryable(CURLcode status) {
    switch (status) {
    case CURLE_COULDNT_CONNECT:
    case CURLE_OPERATION_TIMEDOUT:
    case CURLE_PARTIAL_FILE:
    case CURLE_SEND_ERROR:
    case CURLE_RECV_ERROR:
    case CURLE_SSL_CONNECT_ERROR:
    case CURLE_HTTP2:
    case CURLE_HTTP2_STREAM:
        return true;
    default:
        return false;
    }
}

std::size_t write_download(char* buffer, std::size_t size, std::size_t count, void* userdata) {
    auto& download = *static_cast<Download*>(userdata);
    if (size != 0 && count > std::numeric_limits<std::size_t>::max() / size) {
        return 0;
    }
    const auto bytes = size * count;
    if (bytes > download.remaining || bytes > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max())) {
        return 0;
    }
    download.file.write(buffer, static_cast<std::streamsize>(bytes));
    download.remaining -= bytes;
    return download.file ? bytes : 0;
}

void download_https(const ModelArtifact& artifact, const std::filesystem::path& destination,
                    const HttpsOptions& options, const DownloadProgress& progress) {
    if (!artifact.url.starts_with("https://") || artifact.url.find('\0') != std::string::npos) {
        throw std::invalid_argument("Model downloads require an HTTPS URL");
    }
    static const CurlRuntime runtime;
    std::array<char, CURL_ERROR_SIZE> error{};
    const std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), &curl_easy_cleanup);
    if (!curl) {
        throw std::runtime_error("Could not create a libcurl handle");
    }
    check(curl_easy_setopt(curl.get(), CURLOPT_URL, artifact.url.c_str()));
    check(curl_easy_setopt(curl.get(), CURLOPT_PROTOCOLS_STR, "https"));
    check(curl_easy_setopt(curl.get(), CURLOPT_REDIR_PROTOCOLS_STR, "https"));
    check(curl_easy_setopt(curl.get(), CURLOPT_DISALLOW_USERNAME_IN_URL, 1L));
    check(curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L));
    check(curl_easy_setopt(curl.get(), CURLOPT_MAXREDIRS, 8L));
    check(curl_easy_setopt(curl.get(), CURLOPT_FAILONERROR, 1L));
    check(curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L));
    check(curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 20L));
    check(curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_LIMIT, 1L));
    check(curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_TIME, 60L));
#ifdef _WIN32
    check(curl_easy_setopt(curl.get(), CURLOPT_SSL_OPTIONS, static_cast<long>(CURLSSLOPT_NATIVE_CA)));
#endif
    if (!options.ca_bundle.empty()) {
        auto certificates = detail::read_file(options.ca_bundle);
        const curl_blob bundle{certificates.data(), certificates.size(), CURL_BLOB_COPY};
        check(curl_easy_setopt(curl.get(), CURLOPT_CAINFO_BLOB, &bundle));
    }
    check(curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "CyTextLab"));
    check(curl_easy_setopt(curl.get(), CURLOPT_ERRORBUFFER, error.data()));
    check(curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, &write_download));
    TransferProgress progress_state{progress, {}};
    if (progress) {
        check(curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L));
        check(curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, &report_progress));
        check(curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &progress_state));
    }
    for (unsigned attempt = 0; ; ++attempt) {
        if (progress && !progress(0)) {
            throw std::runtime_error("Model download cancelled");
        }
        Download download{std::ofstream(destination, std::ios::binary),
                          artifact.size.value_or(std::numeric_limits<std::uintmax_t>::max())};
        if (!download.file) {
            throw std::runtime_error("Could not create the staged download file");
        }
        error.fill('\0');
        check(curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &download));
        const auto transfer = curl_easy_perform(curl.get());
        if (progress_state.error) {
            std::rethrow_exception(progress_state.error);
        }
        if (transfer == CURLE_ABORTED_BY_CALLBACK) {
            throw std::runtime_error("Model download cancelled");
        }
        if (attempt < 2 && retryable(transfer)) {
            check(curl_easy_setopt(curl.get(), CURLOPT_FRESH_CONNECT, 1L));
            continue;
        }
        if (transfer != CURLE_OK && error.front()) {
            throw std::runtime_error(std::string("libcurl: ") + error.data());
        }
        check(transfer);
        long status{};
        check(curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status));
        download.file.close();
        if (!download.file || status < 200 || status >= 300) {
            throw std::runtime_error("Model download did not produce a complete HTTP response");
        }
        return;
    }
}

} // namespace

void fetch_https(const ModelArtifact& artifact, const std::filesystem::path& destination) {
    download_https(artifact, destination, {}, {});
}

ArtifactFetcher make_https_fetcher(HttpsOptions options) {
    return make_https_fetcher(std::move(options), {});
}

ArtifactFetcher make_https_fetcher(HttpsOptions options, DownloadProgress progress) {
    return [options = std::move(options), progress = std::move(progress)](
               const ModelArtifact& artifact, const std::filesystem::path& destination) {
        download_https(artifact, destination, options, progress);
    };
}

} // namespace cytextlab
