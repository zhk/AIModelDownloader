// http.h - 基于 WinHTTP 的 HTTP/HTTPS 客户端（无第三方依赖）
#pragma once

#include <windows.h>
#include <winhttp.h>

#include <atomic>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace http {

struct Config {
  int resolveTimeoutMs = 10000;
  int connectTimeoutMs = 15000;
  int sendTimeoutMs = 20000;
  int receiveTimeoutMs = 45000;
  bool verifyTls = true;
  bool systemProxy = true;
  std::string proxy;       // 例: http://127.0.0.1:7890
  std::string proxyBypass; // 逗号分隔
  std::string userAgent = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AIModelDownloader/1.0";
  size_t maxBodyBytes = 64u * 1024u * 1024u;
};

bool init(const Config& cfg);
void shutdown();
const Config& cfg();
std::string errorText(DWORD code);

struct Request {
  std::string url;
  std::string method = "GET";
  std::vector<std::string> headers;  // "Name: value"
  long long rangeStart = -1;         // 闭区间
  long long rangeEnd = -1;
  bool decompress = true;            // API 请求允许 gzip/deflate
  int maxRedirects = 8;
  size_t maxBody = 0;                // 0 => Config::maxBodyBytes
  const std::atomic<bool>* cancel = nullptr;
};

struct Response {
  long long status = 0;
  std::string url;  // 最终 URL
  std::string error;
  std::string body;
  std::vector<std::pair<std::string, std::string>> headers;  // name 已小写
  long long contentLength = -1;
  long long bytesReceived = 0;
  bool cancelled = false;
  bool aborted = false;  // onChunk 返回 false

  bool ok() const { return error.empty() && status >= 200 && status < 300; }
  std::string header(const std::string& name) const;
};

// onChunk(data, len, offset) 返回 false 表示中止本次下载
using ChunkFn = std::function<bool(const char* data, size_t len, long long offset)>;

Response send(const Request& req, const ChunkFn& onChunk = nullptr);

}  // namespace http
