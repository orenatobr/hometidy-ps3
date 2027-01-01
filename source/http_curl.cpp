#include "http_curl.h"

#include <curl/curl.h>

#include <cctype>
#include <map>

namespace http {
namespace {

class CurlClient : public Client {
public:
    CurlClient(std::string caFile, std::string userAgent) : ca_(std::move(caFile)), agent_(std::move(userAgent)) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        multi_ = curl_multi_init();
    }
    ~CurlClient() override {
        drop();
        if (multi_) curl_multi_cleanup(multi_);
        curl_global_cleanup();
    }

    void start(const std::string& url, std::size_t maxBytes) override { begin(url, maxBytes, false); }
    void startHead(const std::string& url) override { begin(url, 1024, true); }

    void begin(const std::string& url, std::size_t maxBytes, bool headOnly) {
        drop();
        headers_seen_.clear();
        body_.clear();
        max_ = maxBytes;
        prog_ = {};
        status_ = 0;
        error_.clear();
        tooLarge_ = false;
        // webMAN's own web server on this console is the one plain-http address the app talks to. It answers itself
        // (no redirect is followed) and may take a while to answer a refresh, so it gets a long total timeout instead
        // of the low-speed rule.
        const bool local = url.compare(0, 16, "http://127.0.0.1") == 0 && (url.size() == 16 || url[16] == '/' || url[16] == ':');
        easy_ = curl_easy_init();
        if (!easy_) return fail("could not start the transfer");
        curl_easy_setopt(easy_, CURLOPT_URL, url.c_str());
        curl_easy_setopt(easy_, CURLOPT_USERAGENT, agent_.c_str());
        curl_easy_setopt(easy_, CURLOPT_WRITEFUNCTION, &CurlClient::onWrite);
        curl_easy_setopt(easy_, CURLOPT_WRITEDATA, this);
        curl_easy_setopt(easy_, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(easy_, CURLOPT_XFERINFOFUNCTION, &CurlClient::onProgress);
        curl_easy_setopt(easy_, CURLOPT_XFERINFODATA, this);
        curl_easy_setopt(easy_, CURLOPT_FOLLOWLOCATION, local ? 0L : 1L);
        curl_easy_setopt(easy_, CURLOPT_MAXREDIRS, 5L);
        curl_easy_setopt(easy_, CURLOPT_PROTOCOLS, local ? CURLPROTO_HTTP : CURLPROTO_HTTPS);  // plain http only for webMAN, never after a redirect
        curl_easy_setopt(easy_, CURLOPT_REDIR_PROTOCOLS, CURLPROTO_HTTPS);
        curl_easy_setopt(easy_, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(easy_, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(easy_, CURLOPT_CAINFO, ca_.c_str());
        curl_easy_setopt(easy_, CURLOPT_ACCEPT_ENCODING, "");  // gzip: the cover lists shrink by about 80%
        curl_easy_setopt(easy_, CURLOPT_CONNECTTIMEOUT, 20L);
        if (local) {
            curl_easy_setopt(easy_, CURLOPT_TIMEOUT, 170L);
        } else {
            curl_easy_setopt(easy_, CURLOPT_LOW_SPEED_LIMIT, 1L);  // give up when nothing arrives for 30 s
            curl_easy_setopt(easy_, CURLOPT_LOW_SPEED_TIME, 30L);
        }
        curl_easy_setopt(easy_, CURLOPT_NOSIGNAL, 1L);
        if (headOnly) curl_easy_setopt(easy_, CURLOPT_NOBODY, 1L);
        curl_easy_setopt(easy_, CURLOPT_HEADERFUNCTION, &CurlClient::onHeader);
        curl_easy_setopt(easy_, CURLOPT_HEADERDATA, this);
        headers_ = curl_slist_append(nullptr, "Accept: application/vnd.github+json");
        curl_easy_setopt(easy_, CURLOPT_HTTPHEADER, headers_);
        if (curl_multi_add_handle(multi_, easy_) != CURLM_OK) return fail("could not start the transfer");
        state_ = State::Running;
    }

    State step() override {
        if (state_ != State::Running) return state_;
        int running = 0;
        curl_multi_perform(multi_, &running);
        int left = 0;
        while (CURLMsg* m = curl_multi_info_read(multi_, &left)) {
            if (m->msg != CURLMSG_DONE) continue;
            if (m->data.result == CURLE_OK) {
                long code = 0;
                curl_easy_getinfo(easy_, CURLINFO_RESPONSE_CODE, &code);
                status_ = static_cast<int>(code);
                state_ = State::Done;
            } else {
                fail(tooLarge_ ? "the answer is larger than expected" : curl_easy_strerror(m->data.result));
            }
        }
        return state_;
    }

    Progress progress() const override { return prog_; }
    int status() const override { return status_; }
    std::string header(const std::string& name) const override {
        const auto it = headers_seen_.find(name);
        return it == headers_seen_.end() ? "" : it->second;
    }
    std::string error() const override { return error_; }
    std::vector<std::uint8_t> take() override { return std::move(body_); }
    void cancel() override {
        drop();
        state_ = State::Idle;
    }

private:
    static size_t onWrite(char* data, size_t size, size_t n, void* self) {
        auto* c = static_cast<CurlClient*>(self);
        const size_t bytes = size * n;
        if (c->body_.size() + bytes > c->max_) {
            c->tooLarge_ = true;
            return 0;  // aborts the transfer
        }
        c->body_.insert(c->body_.end(), reinterpret_cast<std::uint8_t*>(data), reinterpret_cast<std::uint8_t*>(data) + bytes);
        return bytes;
    }
    // Keeps the headers of the last response (a redirect starts over at its next status line).
    static size_t onHeader(char* data, size_t size, size_t n, void* self) {
        auto* c = static_cast<CurlClient*>(self);
        const std::string line(data, size * n);
        if (line.compare(0, 5, "HTTP/") == 0) {
            c->headers_seen_.clear();
            return size * n;
        }
        const auto colon = line.find(':');
        if (colon == std::string::npos) return size * n;
        std::string key = line.substr(0, colon), value = line.substr(colon + 1);
        for (char& ch : key) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.erase(value.begin());
        while (!value.empty() && (value.back() == '\r' || value.back() == '\n' || value.back() == ' ')) value.pop_back();
        c->headers_seen_[key] = value;
        return size * n;
    }
    static int onProgress(void* self, curl_off_t dltotal, curl_off_t dlnow, curl_off_t, curl_off_t) {
        auto* c = static_cast<CurlClient*>(self);
        c->prog_.done = dlnow;
        c->prog_.total = dltotal > 0 ? dltotal : -1;
        return 0;
    }
    void fail(const std::string& why) {
        error_ = why;
        state_ = State::Failed;
        drop();
    }
    void drop() {
        if (easy_) {
            curl_multi_remove_handle(multi_, easy_);
            curl_easy_cleanup(easy_);
            easy_ = nullptr;
        }
        if (headers_) {
            curl_slist_free_all(headers_);
            headers_ = nullptr;
        }
    }

    std::string ca_, agent_;
    CURLM* multi_ = nullptr;
    CURL* easy_ = nullptr;
    curl_slist* headers_ = nullptr;
    State state_ = State::Idle;
    std::vector<std::uint8_t> body_;
    std::size_t max_ = 0;
    bool tooLarge_ = false;
    Progress prog_;
    int status_ = 0;
    std::string error_;
    std::map<std::string, std::string> headers_seen_;
};

}  // namespace

std::unique_ptr<Client> makeCurlClient(const std::string& caFile, const std::string& userAgent) {
    return std::make_unique<CurlClient>(caFile, userAgent);
}

}  // namespace http
