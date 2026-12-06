// http.cpp - WinHTTP 实现（手动跟随重定向，保留 Range 头）
#include "http.h"

#include "util.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#pragma comment(lib, "winhttp.lib")

namespace http {
namespace {

HINTERNET g_session = nullptr;
Config g_cfg;

inline std::wstring s2w(const std::string& s) { return u::utf8ToWide(s); }

bool isRedirect(long long st) { return st == 301 || st == 302 || st == 303 || st == 307 || st == 308; }

// 把 Location 解析成绝对 URL
std::string resolveUrl(const std::string& base, const std::string& loc) {
  std::string l = u::trim(loc);
  if (l.empty()) return std::string();
  if (u::startsWith(l, "http://") || u::startsWith(l, "https://")) return l;
  size_t p = base.find("://");
  if (p == std::string::npos) return l;
  std::string scheme = base.substr(0, p);
  size_t hostStart = p + 3;
  size_t hostEnd = base.find('/', hostStart);
  std::string authority =
      base.substr(hostStart, hostEnd == std::string::npos ? std::string::npos : hostEnd - hostStart);
  if (l[0] == '/') return scheme + "://" + authority + l;
  std::string prefix;
  if (hostEnd == std::string::npos) {
    prefix = scheme + "://" + authority + "/";
  } else {
    size_t lastSlash = base.rfind('/', hostEnd);
    prefix = base.substr(0, lastSlash == std::string::npos ? hostEnd : lastSlash + 1);
  }
  return prefix + l;
}

// 解析 Content-Range: "bytes 0-0/12345" 或 "bytes */12345"
bool parseContentRange(const std::string& v, long long* start, long long* end, long long* total) {
  std::string s = u::trim(v);
  std::string low = u::lower(s);
  if (low.compare(0, 5, "bytes") != 0) return false;
  size_t sl = s.find('/');
  if (sl == std::string::npos) return false;
  std::string t = u::trim(s.substr(sl + 1));
  long long tot = -1;
  if (t != "*" && !t.empty()) tot = atoll(t.c_str());
  if (total) *total = tot;
  std::string range = u::trim(s.substr(5, sl - 5));
  size_t dash = range.find('-');
  if (dash == std::string::npos) return tot > 0;
  if (start) *start = atoll(range.substr(0, dash).c_str());
  if (end) *end = atoll(range.substr(dash + 1).c_str());
  return true;
}

}  // namespace

std::string errorText(DWORD code) {
  switch (code) {
    case 0: return "无错误";
    case ERROR_WINHTTP_CANNOT_CONNECT: return "无法连接服务器";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "域名解析失败(可能需要代理)";
    case ERROR_WINHTTP_TIMEOUT: return "网络超时";
    case ERROR_WINHTTP_CONNECTION_ERROR: return "连接被重置";
    case ERROR_WINHTTP_INVALID_SERVER_RESPONSE: return "服务器响应格式非法";
    case ERROR_WINHTTP_SECURE_FAILURE: return "TLS 证书校验失败";
    case ERROR_WINHTTP_OPERATION_CANCELLED: return "操作已取消";
    case ERROR_WINHTTP_INCORRECT_HANDLE_STATE: return "句柄状态错误";
    case ERROR_WINHTTP_INTERNAL_ERROR: return "WinHTTP 内部错误";
    case ERROR_WINHTTP_UNRECOGNIZED_SCHEME: return "不支持的 URL 协议";
    case ERROR_WINHTTP_INVALID_URL: return "URL 非法";
    case ERROR_WINHTTP_LOGIN_FAILURE: return "认证失败";
    case ERROR_WINHTTP_HEADER_NOT_FOUND: return "响应头不存在";
    case ERROR_WINHTTP_INVALID_OPTION: return "WinHTTP 选项不支持";
    default: break;
  }
  wchar_t* msg = nullptr;
  DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                               FORMAT_MESSAGE_IGNORE_INSERTS,
                           nullptr, code, 0, (LPWSTR)&msg, 0, nullptr);
  std::string out;
  if (n && msg) {
    out = u::trim(u::wideToUtf8(std::wstring(msg, n)));
    LocalFree(msg);
  }
  char buf[32];
  snprintf(buf, sizeof(buf), "0x%08X", (unsigned)code);
  std::string tag = "WinHTTP 错误 ";
  if (u::startsWith(out, "WinHTTP")) tag.clear();
  return (tag + std::string(buf) + (out.empty() ? std::string() : (" " + out)));
}

const Config& cfg() { return g_cfg; }

bool init(const Config& c) {
  g_cfg = c;
  std::string ua = c.userAgent.empty() ? std::string("AIModelDownloader/1.0") : c.userAgent;
  std::wstring wua = s2w(ua);

  DWORD accessType = WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
  std::wstring wproxy, wbypass;
  if (!c.proxy.empty()) {
    accessType = WINHTTP_ACCESS_TYPE_NAMED_PROXY;
    std::string p = c.proxy;
    size_t sp = p.find("://");
    if (sp != std::string::npos) p = p.substr(sp + 3);
    while (!p.empty() && p.back() == '/') p.pop_back();
    wproxy = s2w(p);
    wbypass = s2w(c.proxyBypass);
  }

  g_session = WinHttpOpen(wua.c_str(), accessType, wproxy.empty() ? WINHTTP_NO_PROXY_NAME : wproxy.c_str(),
                          wbypass.empty() ? WINHTTP_NO_PROXY_BYPASS : wbypass.c_str(), 0);
  if (!g_session && accessType == WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY) {
    g_session = WinHttpOpen(wua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                            WINHTTP_NO_PROXY_BYPASS, 0);
  }
  if (!g_session) return false;

  DWORD proto = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
  proto |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
  WinHttpSetOption(g_session, WINHTTP_OPTION_SECURE_PROTOCOLS, &proto, sizeof(proto));

  DWORD maxConn = 64;
  WinHttpSetOption(g_session, WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &maxConn, sizeof(maxConn));
  WinHttpSetOption(g_session, WINHTTP_OPTION_MAX_CONNS_PER_1_0_SERVER, &maxConn, sizeof(maxConn));

  DWORD hdrMax = 1u << 20;
  WinHttpSetOption(g_session, WINHTTP_OPTION_MAX_RESPONSE_HEADER_SIZE, &hdrMax, sizeof(hdrMax));

  WinHttpSetTimeouts(g_session, c.resolveTimeoutMs, c.connectTimeoutMs, c.sendTimeoutMs, c.receiveTimeoutMs);
  return true;
}

void shutdown() {
  if (g_session) {
    WinHttpCloseHandle(g_session);
    g_session = nullptr;
  }
}

std::string Response::header(const std::string& name) const {
  std::string want = u::lower(name);
  for (auto& kv : headers)
    if (kv.first == want) return kv.second;
  return std::string();
}

Response send(const Request& req, const ChunkFn& onChunk) {
  Response r;
  if (!g_session) {
    r.error = "HTTP 未初始化";
    return r;
  }
  Request rq = req;  // 本地副本：重定向时可能需要改写 method / Range
  std::string url = rq.url;
  std::string method = rq.method.empty() ? std::string("GET") : rq.method;
  const size_t bodyLimit = rq.maxBody ? rq.maxBody : g_cfg.maxBodyBytes;

  for (int hop = 0; hop <= rq.maxRedirects; ++hop) {
    r.status = 0;
    r.error.clear();
    r.headers.clear();
    r.body.clear();
    r.contentLength = -1;
    r.url = url;

    std::wstring wurl = s2w(url);
    URL_COMPONENTS ic{};
    ic.dwStructSize = sizeof(ic);
    wchar_t scheme[16] = {0};
    wchar_t host[512] = {0};
    wchar_t user[64] = {0};
    wchar_t pass[64] = {0};
    std::wstring pathBuf(wurl.size() + 4, L'\0');
    std::wstring extraBuf(wurl.size() + 4, L'\0');
    ic.lpszScheme = scheme;
    ic.dwSchemeLength = 15;
    ic.lpszHostName = host;
    ic.dwHostNameLength = 511;
    ic.lpszUserName = user;
    ic.dwUserNameLength = 63;
    ic.lpszPassword = pass;
    ic.dwPasswordLength = 63;
    ic.lpszUrlPath = pathBuf.data();
    ic.dwUrlPathLength = (DWORD)pathBuf.size() - 1;
    ic.lpszExtraInfo = extraBuf.data();
    ic.dwExtraInfoLength = (DWORD)extraBuf.size() - 1;

    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &ic)) {
      r.error = "URL 非法: " + url + " / " + errorText(GetLastError());
      return r;
    }
    std::wstring hostW(host, ic.dwHostNameLength);
    std::wstring pathW(pathBuf.data(), ic.dwUrlPathLength);
    pathW.append(extraBuf.data(), ic.dwExtraInfoLength);
    if (pathW.empty()) pathW = L"/";
    bool https = (ic.nScheme == INTERNET_SCHEME_HTTPS);

    HINTERNET hc = WinHttpConnect(g_session, hostW.c_str(), ic.nPort, 0);
    if (!hc) {
      r.error = "连接失败: " + u::wideToUtf8(hostW) + " / " + errorText(GetLastError());
      return r;
    }
    std::wstring wmethod = s2w(method);
    static const wchar_t* kAcceptAll[] = {L"*/*", nullptr};
    HINTERNET hr = WinHttpOpenRequest(hc, wmethod.c_str(), pathW.c_str(), nullptr, WINHTTP_NO_REFERER,
                                      kAcceptAll, https ? WINHTTP_FLAG_SECURE : 0);
    if (!hr) {
      r.error = "创建请求失败 / " + errorText(GetLastError());
      WinHttpCloseHandle(hc);
      return r;
    }

    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(hr, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));

    if (https && !g_cfg.verifyTls) {
      DWORD sec = SECURITY_FLAG_IGNORE_UNKNOWN_CA | SECURITY_FLAG_IGNORE_CERT_CN_INVALID |
                  SECURITY_FLAG_IGNORE_CERT_DATE_INVALID;
      WinHttpSetOption(hr, WINHTTP_OPTION_SECURITY_FLAGS, &sec, sizeof(sec));
    }
    if (rq.decompress) {
      DWORD dec = WINHTTP_DECOMPRESSION_FLAG_ALL;
      WinHttpSetOption(hr, WINHTTP_OPTION_DECOMPRESSION, &dec, sizeof(dec));
    }
    DWORD rbuf = 256u * 1024u;
    WinHttpSetOption(hr, WINHTTP_OPTION_READ_BUFFER_SIZE, &rbuf, sizeof(rbuf));

    std::vector<std::string> hdrs;
    hdrs.push_back("Accept: */*");
    if (!rq.decompress) hdrs.push_back("Accept-Encoding: identity");
    if (rq.rangeStart >= 0) {
      char rb[96];
      if (rq.rangeEnd >= 0)
        snprintf(rb, sizeof(rb), "Range: bytes=%lld-%lld", rq.rangeStart, rq.rangeEnd);
      else
        snprintf(rb, sizeof(rb), "Range: bytes=%lld-", rq.rangeStart);
      hdrs.push_back(rb);
    }
    for (auto& h : rq.headers)
      if (!h.empty()) hdrs.push_back(h);

    bool bad = false;
    for (auto& h : hdrs) {
      std::wstring wh = s2w(h);
      if (!WinHttpAddRequestHeaders(hr, wh.c_str(), (DWORD)-1,
                                    WINHTTP_ADDREQ_FLAG_ADD | WINHTTP_ADDREQ_FLAG_REPLACE)) {
        DWORD e = GetLastError();
        if (e != ERROR_WINHTTP_HEADER_ALREADY_EXISTS) {
          r.error = "添加请求头失败: " + h + " / " + errorText(e);
          bad = true;
          break;
        }
      }
    }
    if (bad) {
      WinHttpCloseHandle(hr);
      WinHttpCloseHandle(hc);
      return r;
    }

    if (!WinHttpSendRequest(hr, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0)) {
      DWORD e = GetLastError();
      r.error = errorText(e);
      if (rq.cancel && rq.cancel->load()) r.cancelled = true;
      WinHttpCloseHandle(hr);
      WinHttpCloseHandle(hc);
      return r;
    }
    if (!WinHttpReceiveResponse(hr, nullptr)) {
      r.error = errorText(GetLastError());
      WinHttpCloseHandle(hr);
      WinHttpCloseHandle(hc);
      return r;
    }

    DWORD status = 0, idx = WINHTTP_NO_HEADER_INDEX, sz = sizeof(status);
    if (WinHttpQueryHeaders(hr, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, &idx))
      r.status = status;

    idx = WINHTTP_NO_HEADER_INDEX;
    sz = 0;
    if (WinHttpQueryHeaders(hr, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &sz,
                            &idx) ||
        GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
      std::vector<wchar_t> hb(sz / sizeof(wchar_t) + 2, L'\0');
      idx = WINHTTP_NO_HEADER_INDEX;
      if (WinHttpQueryHeaders(hr, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, hb.data(), &sz,
                              &idx)) {
        std::string all = u::wideToUtf8(std::wstring(hb.data(), sz / sizeof(wchar_t)));
        bool firstLine = true;
        for (auto& line : u::split(all, '\n', true)) {
          std::string ln = u::trim(line);
          if (ln.empty()) continue;
          if (firstLine) {
            firstLine = false;
            continue;
          }
          size_t c = ln.find(':');
          if (c == std::string::npos) continue;
          r.headers.emplace_back(u::lower(u::trim(ln.substr(0, c))), u::trim(ln.substr(c + 1)));
        }
      }
    }
    std::string cl = r.header("content-length");
    if (!cl.empty()) r.contentLength = atoll(cl.c_str());

    {
      DWORD ul = 0;
      WinHttpQueryOption(hr, WINHTTP_OPTION_URL, nullptr, &ul);
      if (ul > 4) {
        std::vector<wchar_t> ub(ul / sizeof(wchar_t) + 2, L'\0');
        if (WinHttpQueryOption(hr, WINHTTP_OPTION_URL, ub.data(), &ul))
          r.url = u::wideToUtf8(std::wstring(ub.data(), (ul / sizeof(wchar_t)) - 1));
      }
    }

    if (isRedirect(r.status)) {
      std::string loc = r.header("location");
      WinHttpCloseHandle(hr);
      WinHttpCloseHandle(hc);
      if (loc.empty()) {
        r.error = "重定向缺少 Location";
        return r;
      }
      url = resolveUrl(r.url, loc);
      if (r.status == 303) {
        method = "GET";
        rq.rangeStart = -1;
        rq.rangeEnd = -1;
      }
      if (hop == rq.maxRedirects) {
        r.error = "重定向次数过多";
        return r;
      }
      continue;
    }

    // 关键保护：请求了 Range，但服务器没有按 Range 返回（无 206 / 无 Content-Range，
    // 或 Content-Range 起点不符），此时响应体起点与请求不同，直接写入会造成数据错位。
    // 注意：部分站点(如魔搭)返回 200 但同时给出正确的 Content-Range，这是可用的。
    bool rangeMismatch = false;
    if (rq.rangeStart >= 0 && r.ok()) {
      std::string cr = r.header("content-range");
      long long cs = -1, ce = -1, ct = -1;
      bool hasCr = parseContentRange(cr, &cs, &ce, &ct);
      if (r.status != 206 && !hasCr)
        rangeMismatch = true;
      else if (hasCr && cs >= 0 && cs != rq.rangeStart)
        rangeMismatch = true;
    }
    const bool wantBody = r.ok() && !rangeMismatch;
    const size_t kChunk = 256u * 1024u;
    std::vector<char> buf(kChunk);
    long long offset = rq.rangeStart >= 0 ? rq.rangeStart : 0;
    if (rangeMismatch) {
      r.error = "服务器未按 Range 返回数据";
      r.aborted = true;
    } else
    for (;;) {
      if (rq.cancel && rq.cancel->load()) {
        r.cancelled = true;
        r.error = "已取消";
        break;
      }
      DWORD avail = 0;
      if (!WinHttpQueryDataAvailable(hr, &avail)) {
        DWORD e = GetLastError();
        if (e != ERROR_WINHTTP_OPERATION_CANCELLED) r.error = errorText(e);
        else
          r.cancelled = true;
        break;
      }
      if (avail == 0) break;
      DWORD toRead = avail > (DWORD)kChunk ? (DWORD)kChunk : avail;
      DWORD got = 0;
      if (!WinHttpReadData(hr, buf.data(), toRead, &got)) {
        r.error = errorText(GetLastError());
        break;
      }
      if (got == 0) break;
      r.bytesReceived += got;
      if (wantBody) {
        if (onChunk) {
          if (!onChunk(buf.data(), got, offset)) {
            r.aborted = true;
            break;
          }
        } else {
          r.body.append(buf.data(), got);
          if (r.body.size() > bodyLimit) {
            r.error = "响应体超过上限";
            r.aborted = true;
            break;
          }
        }
      } else if (r.body.size() < 4096) {
        size_t take = std::min<size_t>((size_t)got, 4096 - r.body.size());
        r.body.append(buf.data(), take);
      }
      offset += (long long)got;
    }

    WinHttpCloseHandle(hr);
    WinHttpCloseHandle(hc);
    return r;
  }
  return r;
}

}  // namespace http
