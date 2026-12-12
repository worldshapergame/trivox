#pragma once
// A plain HTTP/1.1 client (http:// only) for a server on this computer or this network: the local AI a player runs
// (Ollama, llama.cpp's server, LM Studio). Blocking: run it on a thread of its own. The body may come in pieces as it
// arrives (a model's words as it writes them), chunked or not.
#include <atomic>
#include <functional>
#include <string>

struct HttpRequest {
  std::string method = "POST";
  std::string url;  // http://host[:port]/path
  std::string body;
  std::string contentType = "application/json";
  int connectTimeoutMs = 5000;
  int timeoutMs = 30 * 60 * 1000;  // the whole answer (a model thinking long may take many minutes)
};

struct HttpResponse {
  int status = 0;     // 0: no answer (error says why)
  std::string body;   // (all of it, up to 64 MB)
  std::string error;
};

// url's parts: false when it is not http://host[:port][/path]
bool httpParseUrl(const std::string& url, std::string& host, int& port, std::string& path);
// onBody: the body's bytes as they arrive (return false to stop reading); cancel: set from another thread to give up
// within a tenth of a second
HttpResponse httpFetch(const HttpRequest& req, const std::atomic<bool>* cancel = nullptr,
                       const std::function<bool(const char* data, size_t n)>& onBody = nullptr);
