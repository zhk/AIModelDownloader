// sites.cpp
#include "sites.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>
#include <thread>

#include "http.h"
#include "json.h"
#include "log.h"
#include "util.h"

namespace {

// URL 路径转义（保留 '/'）
std::string escPath(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : s) {
    bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                      c == '-' || c == '_' || c == '.' || c == '~' || c == '/';
    if (unreserved)
      out.push_back((char)c);
    else {
      out.push_back('%');
      out.push_back(hex[c >> 4]);
      out.push_back(hex[c & 15]);
    }
  }
  return out;
}

std::string fillTpl(const std::string& tpl, const std::string& repo, const std::string& rev,
                    const std::string& path, const std::string& q, int page) {
  std::string r = tpl;
  r = u::replaceAll(r, "{repo}", escPath(repo));
  r = u::replaceAll(r, "{rev}", escPath(rev));
  r = u::replaceAll(r, "{path}", escPath(path));
  r = u::replaceAll(r, "{q}", u::urlEncode(q));
  if (page > 0) r = u::replaceAll(r, "{page}", std::to_string(page));
  return r;
}

// Content-Range: bytes 0-0/12345   或   bytes */12345
bool parseContentRange(const std::string& v, long long& total) {
  std::string s = u::trim(v);
  size_t sl = s.find('/');
  if (sl == std::string::npos) return false;
  std::string t = u::trim(s.substr(sl + 1));
  if (t.empty() || t == "*") return false;
  total = atoll(t.c_str());
  return total > 0;
}

std::string statusText(long long st) {
  switch (st) {
    case 0: return "无响应";
    case 400: return "请求非法";
    case 401: return "需要认证(token)，或仓库不存在/名称写错";
    case 403: return "禁止访问(需同意协议或 token)";
    case 404: return "未找到";
    case 407: return "需要代理认证";
    case 416: return "范围不满足";
    case 429: return "请求过多(限流)";
    case 500: return "服务器错误";
    case 502: return "网关错误";
    case 503: return "服务不可用";
    case 504: return "网关超时";
    default: return "";
  }
}

std::string httpErrText(const http::Response& r) {
  if (!r.error.empty()) return r.error;
  std::string d = statusText(r.status);
  return "HTTP " + std::to_string(r.status) + (d.empty() ? std::string() : (" " + d));
}

void collectHfTree(const js::Value& root, std::vector<FileEntry>& out, const std::string& siteId) {
  const std::vector<js::Value>* arr = root.asArr();
  if (!arr) return;
  for (auto& e : *arr) {
    const js::Value* tp = e.at("type");
    if (tp && tp->asStr() == "directory") continue;
    const js::Value* pp = e.at("path");
    std::string p = pp ? pp->asStr() : std::string();
    if (p.empty()) continue;
    FileEntry fe;
    fe.path = p;
    fe.siteId = siteId;
    const js::Value* sz = e.at("size");
    if (sz) fe.size = (long long)sz->asNum(-1);
    const js::Value* lfs = e.at("lfs");
    if (lfs) {
      const js::Value* oid = lfs->at("oid");
      if (oid) fe.sha256 = oid->asStr();
      const js::Value* ls = lfs->at("size");
      if (ls && fe.size < 0) fe.size = (long long)ls->asNum(-1);
    }
    out.push_back(fe);
  }
}

void collectMsTree(const js::Value& root, std::vector<FileEntry>& out, const std::string& siteId,
                   long long& totalOut) {
  const js::Value* data = root.at("Data");
  const js::Value* files = data ? data->at("Files") : root.at("Files");
  if (!files) files = root.at("files");
  if (!files) return;
  const std::vector<js::Value>* arr = files->asArr();
  if (!arr) return;
  for (auto& e : *arr) {
    std::string p = e.at("Path") ? e.at("Path")->asStr() : (e.at("Name") ? e.at("Name")->asStr() : std::string());
    if (p.empty()) continue;
    const js::Value* tp = e.at("Type");
    if (tp && u::lower(tp->asStr()) == "tree") continue;
    FileEntry fe;
    fe.path = p;
    fe.siteId = siteId;
    if (e.at("Size")) fe.size = (long long)e.at("Size")->asNum(-1);
    if (e.at("Sha256")) fe.sha256 = e.at("Sha256")->asStr();
    out.push_back(fe);
  }
  if (data && data->at("TotalCount")) totalOut = (long long)data->at("TotalCount")->asNum(0);
}

std::string nextLink(const http::Response& r) {
  std::string link = r.header("link");
  if (link.empty()) return std::string();
  std::string low = u::lower(link);
  size_t pos = 0;
  while (pos < link.size()) {
    size_t lt = link.find('<', pos);
    if (lt == std::string::npos) break;
    size_t gt = link.find('>', lt);
    if (gt == std::string::npos) break;
    size_t segEnd = link.find(',', gt);
    std::string seg = link.substr(gt + 1, (segEnd == std::string::npos ? link.size() : segEnd) - (gt + 1));
    if (u::lower(seg).find("rel=\"next\"") != std::string::npos) return link.substr(lt + 1, gt - lt - 1);
    pos = segEnd == std::string::npos ? link.size() : segEnd + 1;
  }
  (void)low;
  return std::string();
}

const char* kDefaultInclude[] = {"*.safetensors", "*.bin",        "*.gguf",     "*.ggml",   "*.pt",
                                 "*.pth",         "*.ckpt",       "*.onnx",     "*.msgpack", "*.h5",
                                 "*.tflite",      "*.model",      "*.snap",     "*.pack",   "*.jinja",
                                 "*.index.json",  "config.json",  "*.json",     "*.txt",     "*.py",
                                 "*.md",          "LICENSE"};

bool matchesInclude(const std::string& path, const std::vector<std::string>& globs) {
  if (globs.empty()) {
    for (auto& g : kDefaultInclude)
      if (u::wildcardMatch(g, path)) return true;
    return false;
  }
  for (auto& g : globs) {
    if (g.empty()) continue;
    if (g.find('*') != std::string::npos || g.find('?') != std::string::npos) {
      if (u::wildcardMatch(g, path)) return true;
    } else if (u::iequals(u::baseName(path), g) || u::endsWith(path, g)) {
      return true;
    }
  }
  return false;
}

std::string treeUrlFor(const Site& s, const std::string& repo, const std::string& rev, int page) {
  std::string r = rev.empty() ? s.defaultRev : rev;
  return fillTpl(s.treeTpl, repo, r, "", "", page > 0 ? page : 1);
}

std::string searchUrlFor(const Site& s, const std::string& q) {
  return fillTpl(s.searchTpl, "", "", "", q, 0);
}

// 部分 ComfyUI 重打包仓库的仓库名与权重文件名对不上，HF 的 api/models?search=
// 只匹配仓库名，纯文件名搜不到（例如 FastH3 的 int8_convrot 权重）。
// 这里按文件名前缀列出少量候选仓库，命中后优先查它们的文件列表；没命中时
// 仍走原来的搜索 API 兜底，避免影响其它模型。
struct KnownRepoRule {
  const char* prefix;      // 文件名前缀（小写）
  const char* repos[4];    // 候选仓库，按优先级
  int count;
};

const KnownRepoRule kKnownRepoRules[] = {
    {"fastvideo_fasth3_8step_v2_pruned_",
     {"FastVideo/FastVideo-FastH3-Comfy", "Comfy-Org/FastVideo-FastH3"}, 2},
    {"fasth3_omniref_8step_pruned_", {"FastVideo/FastH3-Omni-Comfy"}, 1},
    {"fastvideo_fasth3_trim_8step_", {"FastVideo/FastVideo-FastH3-Trim-Comfy"}, 1},
};

// 文件列表 API 都不可用时，按 ComfyUI 常见目录猜直链路径（探测会过滤掉 404）
const char* kKnownDirs[] = {"diffusion_models/", "text_encoders/", "vae/"};

void pushUniqueRepo(std::vector<std::string>& out, const std::string& id) {
  if (id.empty()) return;
  for (auto& x : out)
    if (u::iequals(x, id)) return;
  out.push_back(id);
}

std::vector<std::string> knownReposForFile(const std::string& fileName) {
  std::vector<std::string> out;
  std::string low = u::lower(fileName);
  for (const auto& rule : kKnownRepoRules) {
    if (!u::startsWith(low, rule.prefix)) continue;
    for (int i = 0; i < rule.count; ++i) pushUniqueRepo(out, rule.repos[i]);
  }
  return out;
}

}  // namespace

std::vector<Site> SiteRegistry::builtin() {
  std::vector<Site> v;
  v.push_back({"hf", "HuggingFace", "https://huggingface.co/{repo}/resolve/{rev}/{path}",
               "https://huggingface.co/api/models/{repo}/tree/{rev}?recursive=true",
               "https://huggingface.co/api/models?search={q}&limit=25", "hf", "main", true});
  v.push_back({"hf-mirror", "HF镜像(hf-mirror)", "https://hf-mirror.com/{repo}/resolve/{rev}/{path}",
               "https://hf-mirror.com/api/models/{repo}/tree/{rev}?recursive=true",
               "https://hf-mirror.com/api/models?search={q}&limit=25", "hf", "main", true});
  v.push_back({"modelscope", "魔搭ModelScope", "https://www.modelscope.cn/models/{repo}/resolve/{rev}/{path}",
               "https://www.modelscope.cn/api/v1/models/{repo}/repo/files?Revision={rev}&PageSize=1000&PageNumber={page}",
               "", "modelscope", "master", true});
  v.push_back({"aifasthub", "aifasthub镜像", "https://aifasthub.com/{repo}/resolve/{rev}/{path}", "", "", "hf",
               "main", false});
  return v;
}

void SiteRegistry::configure(const Settings& st) {
  sites = builtin();
  auto ensure = [&](const std::string& id) -> Site* {
    if (id.empty()) return nullptr;
    Site* s = findMut(id);
    if (!s) {
      Site ns;
      ns.id = u::lower(id);
      ns.label = id;
      ns.kind = "hf";
      ns.defaultRev = "main";
      ns.enabled = true;
      sites.push_back(ns);
      s = findMut(ns.id);
    }
    return s;
  };
  for (auto& ov : st.siteOverride) {
    std::string id = u::lower(u::trim(ov.first));
    if (id.empty()) continue;
    Site* s = ensure(id);
    s->resolveTpl = u::trim(ov.second);
    if (s->resolveTpl.empty()) s->enabled = false;
  }
  for (auto& ov : st.siteTree) {
    Site* s = ensure(u::lower(u::trim(ov.first)));
    if (s) s->treeTpl = u::trim(ov.second);
  }
  for (auto& ov : st.siteSearch) {
    Site* s = ensure(u::lower(u::trim(ov.first)));
    if (s) s->searchTpl = u::trim(ov.second);
  }
  std::vector<std::string> want = u::splitComma(st.sitesCsv);
  if (!want.empty()) {
    for (auto& s : sites) s.enabled = false;
    for (auto& w : want) ensure(w)->enabled = true;
  }
}

const Site* SiteRegistry::find(const std::string& id) const {
  std::string want = u::lower(u::trim(id));
  for (auto& s : sites)
    if (u::lower(s.id) == want) return &s;
  return nullptr;
}

Site* SiteRegistry::findMut(const std::string& id) { return const_cast<Site*>(find(id)); }

std::vector<const Site*> SiteRegistry::active() const {
  std::vector<const Site*> out;
  for (auto& s : sites)
    if (s.enabled && !s.resolveTpl.empty()) out.push_back(&s);
  return out;
}

std::string SiteRegistry::resolveUrl(const Site& s, const std::string& repo, const std::string& rev,
                                     const std::string& path) const {
  std::string r = rev.empty() ? s.defaultRev : rev;
  return fillTpl(s.resolveTpl, repo, r, path, "", 0);
}

std::string SiteRegistry::treeUrl(const Site& s, const std::string& repo, const std::string& rev) const {
  std::string r = rev.empty() ? s.defaultRev : rev;
  return fillTpl(s.treeTpl, repo, r, "", "", 1);
}

std::string SiteRegistry::searchUrl(const Site& s, const std::string& q) const {
  return fillTpl(s.searchTpl, "", "", "", q, 0);
}

Probe probeUrl(const std::string& url, const std::string& token, const std::atomic<bool>* cancel) {
  Probe p;
  p.url = url;
  http::Request rq;
  rq.url = url;
  rq.method = "GET";
  rq.rangeStart = 0;
  rq.rangeEnd = 0;
  rq.decompress = false;
  rq.maxBody = 64;
  rq.cancel = cancel;
  if (!token.empty()) rq.headers.push_back("Authorization: Bearer " + token);

  http::Response r = http::send(rq, [](const char*, size_t, long long) { return false; });
  p.status = r.status;
  p.cancelled = r.cancelled;
  if (!r.error.empty() && !r.aborted) p.error = r.error;

  // 站点行为差异较大：HF 返回 206；魔搭返回 200 但带正确的 Content-Range。
  // 只要 Content-Range 给出总大小，就认为该站点支持分块。
  long long total = 0;
  bool hasCr = parseContentRange(r.header("content-range"), total);
  if (hasCr && total > 0) {
    p.size = total;
    p.ranges = true;
  } else if (r.status == 200) {
    p.ranges = false;
    p.size = r.contentLength;
    if (p.size <= 0) p.error = "无法确定文件大小";
  } else if (r.status == 206) {
    p.ranges = true;
    p.error = "无法确定文件大小";
  }
  if (p.size <= 0 && p.error.empty()) p.error = httpErrText(r);
  if (p.size <= 0 && p.error.empty() && p.cancelled) p.error = "已取消";
  p.detail = p.error;
  return p;
}

std::vector<FileEntry> listSiteFiles(const Site& s, const std::string& repo, const std::string& rev,
                                     const std::string& token, const std::atomic<bool>* cancel,
                                     std::string* err) {
  std::vector<FileEntry> out;
  if (s.treeTpl.empty()) {
    if (err) *err = "站点不支持文件列表";
    return out;
  }
  long long total = 0;

  auto fetch = [&](const std::string& url, http::Response& resp) -> bool {
    http::Request rq;
    rq.url = url;
    rq.decompress = true;
    rq.maxBody = 32u * 1024u * 1024u;
    rq.cancel = cancel;
    if (!token.empty()) rq.headers.push_back("Authorization: Bearer " + token);
    http::Response r = http::send(rq);
    if (!r.ok()) {
      if (err && out.empty()) *err = httpErrText(r);
      return false;
    }
    js::Value root;
    std::string jerr;
    if (!js::parse(r.body, root, &jerr)) {
      if (err && out.empty()) *err = "列表 JSON 解析失败: " + jerr;
      return false;
    }
    if (s.kind == "modelscope")
      collectMsTree(root, out, s.id, total);
    else
      collectHfTree(root, out, s.id);
    resp = std::move(r);
    return true;
  };

  if (s.kind == "modelscope") {
    for (int page = 1; page <= 10; ++page) {
      if (cancel && cancel->load()) break;
      size_t before = out.size();
      http::Response resp;
      if (!fetch(treeUrlFor(s, repo, rev, page), resp)) break;
      if (out.size() == before) break;
      if (total > 0 && (long long)out.size() >= total) break;
    }
  } else {
    std::string url = treeUrlFor(s, repo, rev, 1);
    for (int hop = 0; hop < 20 && !url.empty(); ++hop) {
      if (cancel && cancel->load()) break;
      size_t before = out.size();
      http::Response resp;
      if (!fetch(url, resp)) break;
      url = nextLink(resp);
      if (url.empty() || out.size() == before) break;
    }
  }
  return out;
}

std::vector<std::string> searchSiteRepos(const Site& s, const std::string& q, const std::string& token,
                                         const std::atomic<bool>* cancel, std::string* err) {
  std::vector<std::string> out;
  if (s.searchTpl.empty()) {
    if (err) *err = "站点不支持搜索";
    return out;
  }
  http::Request rq;
  rq.url = searchUrlFor(s, q);
  rq.decompress = true;
  rq.maxBody = 8u * 1024u * 1024u;
  rq.cancel = cancel;
  if (!token.empty()) rq.headers.push_back("Authorization: Bearer " + token);
  http::Response r = http::send(rq);
  if (!r.ok()) {
    if (err) *err = httpErrText(r);
    return out;
  }
  js::Value root;
  std::string jerr;
  if (!js::parse(r.body, root, &jerr)) {
    if (err) *err = "搜索 JSON 解析失败: " + jerr;
    return out;
  }
  const std::vector<js::Value>* arr = root.asArr();
  if (arr) {
    for (auto& e : *arr) {
      const js::Value* id = e.at("id");
      if (id) out.push_back(id->asStr());
    }
  }
  return out;
}

// ---------------------------------------------------------------- 解析

Resolver::Resolver(const SiteRegistry& reg, const Settings& st) : reg_(reg), st_(st) {}

std::string Resolved::fileName() const { return u::baseName(path); }

bool Resolver::hasTreeApi(const Site& s) const { return !s.treeTpl.empty(); }

std::vector<FileEntry> Resolver::listRepo(const std::string& repo, const std::string& rev,
                                          const std::atomic<bool>* cancel, std::vector<std::string>* notes,
                                          std::string* err) {
  std::string key = u::lower(repo) + "|" + rev;
  auto it = listCache_.find(key);
  if (it != listCache_.end()) return it->second;

  std::vector<FileEntry> merged;
  std::map<std::string, size_t> index;
  std::set<std::string> shaConflict;
  bool any = false;
  for (const Site* s : reg_.active()) {
    if (!hasTreeApi(*s)) continue;
    std::string e;
    std::vector<FileEntry> fe = listSiteFiles(*s, repo, rev, st_.token, cancel, &e);
    if (fe.empty()) {
      if (notes && !e.empty()) notes->push_back(s->label + " 列表: " + e);
      continue;
    }
    any = true;
    for (auto& f : fe) {
      std::string k = u::lower(f.path);
      auto pos = index.find(k);
      if (pos == index.end()) {
        index[k] = merged.size();
        merged.push_back(f);
      } else {
        FileEntry& d = merged[pos->second];
        if (d.size < 0 && f.size >= 0) d.size = f.size;
        if (!d.sha256.empty() && !f.sha256.empty() && d.sha256 != f.sha256) shaConflict.insert(k);
        if (d.sha256.empty() && !f.sha256.empty()) d.sha256 = f.sha256;
      }
    }
  }
  // 不同站点同一文件校验值不一致时不做校验，避免误判
  for (auto& k : shaConflict) {
    auto pos = index.find(k);
    if (pos != index.end()) {
      merged[pos->second].sha256.clear();
      if (notes) notes->push_back(merged[pos->second].path + " 各站点 sha256 不一致，跳过校验");
    }
  }
  if (!any && err && err->empty()) *err = "所有站点的文件列表都不可用";
  listCache_[key] = merged;
  return merged;
}

Resolved Resolver::probeSources(const std::string& spec, const std::string& repo, const std::string& rev,
                                const std::string& path, const std::string& knownSha, long long knownSize,
                                const std::atomic<bool>* cancel, std::vector<std::string>* notes) {
  Resolved r;
  r.spec = spec;
  r.repo = repo;
  r.rev = rev;
  r.path = path;
  r.sha256 = knownSha;

  std::vector<const Site*> sites = reg_.active();
  std::vector<Probe> probes(sites.size());
  std::vector<std::thread> th;
  th.reserve(sites.size());
  for (size_t i = 0; i < sites.size(); ++i) {
    th.emplace_back([&, i]() {
      std::string url = reg_.resolveUrl(*sites[i], repo, rev, path);
      probes[i] = probeUrl(url, st_.token, cancel);
    });
  }
  for (auto& t : th) t.join();

  long long bestSize = knownSize;
  std::vector<std::string> fails;
  bool anyCancel = false;
  for (size_t i = 0; i < sites.size(); ++i) {
    const Probe& p = probes[i];
    Source src;
    src.siteId = sites[i]->id;
    src.label = sites[i]->label;
    src.url = reg_.resolveUrl(*sites[i], repo, rev, path);
    src.rev = rev.empty() ? sites[i]->defaultRev : rev;
    src.status = p.status;
    src.size = p.size;
    src.ranges = p.ranges;
    src.error = p.error;
    src.priority = (int)i;
    if (p.ok()) {
      if (bestSize <= 0) bestSize = p.size;
      if (p.size == bestSize) {
        r.sources.push_back(src);
      } else if (notes) {
        notes->push_back(sites[i]->label + " 大小不一致(" + u::fmtBytes((double)p.size) + ")，已忽略");
      }
    } else if (p.cancelled) {
      anyCancel = true;
    } else {
      std::string msg = sites[i]->id + ": " + (p.detail.empty() ? "不可用" : p.detail);
      fails.push_back(msg);
      if (notes) notes->push_back(msg);
    }
  }
  if (bestSize > 0) r.size = bestSize;
  if (r.sources.empty()) {
    if (anyCancel)
      r.error = "已取消";
    else
      r.error = fails.empty() ? "没有可用站点" : ("所有站点都不可用 -> " + u::join(fails, "；"));
  } else {
    std::stable_sort(r.sources.begin(), r.sources.end(),
                     [](const Source& a, const Source& b) { return a.priority < b.priority; });
  }
  return r;
}

std::vector<Resolved> Resolver::resolve(const std::string& specIn, const std::atomic<bool>* cancel,
                                        std::vector<std::string>* notes) {
  std::vector<Resolved> out;
  std::string spec = u::trim(specIn);
  if (spec.empty()) return out;

  // 1) 直接 URL
  if (u::startsWith(spec, "http://") || u::startsWith(spec, "https://")) {
    Resolved r;
    r.spec = spec;
    r.repo = "";
    r.rev = "";
    r.path = u::baseName(spec.substr(spec.find("://") + 3));
    Source s;
    s.siteId = "url";
    s.label = "自定义 URL";
    s.url = spec;
    Probe p = probeUrl(spec, st_.token, cancel);
    s.status = p.status;
    s.size = p.size;
    s.ranges = p.ranges;
    s.error = p.error;
    if (p.ok()) {
      r.size = p.size;
      r.sources.push_back(s);
    } else {
      r.error = p.error.empty() ? "不可用" : p.error;
    }
    out.push_back(r);
    return out;
  }

  // 2) 拆分仓库 / 路径
  std::string cleaned = spec;
  while (!cleaned.empty() && (cleaned.front() == '/' || cleaned.back() == '/')) {
    if (cleaned.front() == '/') cleaned.erase(cleaned.begin());
    if (!cleaned.empty() && cleaned.back() == '/') cleaned.pop_back();
  }
  std::vector<std::string> seg = u::split(cleaned, '/', true);
  if (seg.empty()) return out;

  std::string repoPart, filePart;
  if (seg.size() >= 3) {
    repoPart = seg[0] + "/" + seg[1];
    std::vector<std::string> rest(seg.begin() + 2, seg.end());
    filePart = u::join(rest, "/");
  } else if (seg.size() == 2) {
    repoPart = cleaned;
    filePart = "*";
  } else {
    repoPart = "";
    filePart = seg[0];
  }

  std::string rev;
  size_t at = repoPart.find('@');
  if (at != std::string::npos) {
    rev = repoPart.substr(at + 1);
    repoPart = repoPart.substr(0, at);
  }
  if (rev.empty() && !revOverride.empty()) rev = revOverride;

  // 3) 需要文件列表：目录下载 / 通配符 / 纯文件名
  bool wildcard = filePart.find('*') != std::string::npos || filePart.find('?') != std::string::npos;
  if (repoPart.empty()) {
    // 只给了文件名：先查已知仓库规则（重打包仓库名与文件名不一致），再搜仓库兜底
    std::vector<std::string> repos = knownReposForFile(filePart);
    Resolved chosen;  // 找到文件但所有站点都探测失败时，保留错误信息

    auto tryRepos = [&](const std::vector<std::string>& candidates, bool allowGuess) -> bool {
      for (auto& rid : candidates) {
        std::string e;
        std::vector<FileEntry> files = listRepo(rid, "", cancel, nullptr, &e);
        for (auto& f : files) {
          if (!u::iequals(u::baseName(f.path), filePart) && !u::wildcardMatch(filePart, f.path)) continue;
          Resolved r = probeSources(spec, rid, rev, f.path, f.sha256, f.size, cancel, notes);
          if (r.ok()) {
            if (notes) notes->push_back("文件名定位: " + rid + "/" + f.path);
            out.push_back(std::move(r));
            return true;
          }
          if (chosen.error.empty()) chosen = std::move(r);
        }
        // 列表 API 全挂了才猜路径；探测本身会过滤 404，不会误判
        if (allowGuess && files.empty()) {
          for (const char* dir : kKnownDirs) {
            std::string guess = std::string(dir) + filePart;
            Resolved r = probeSources(spec, rid, rev, guess, "", -1, cancel, notes);
            if (r.ok()) {
              if (notes) notes->push_back("文件名定位(路径探测): " + rid + "/" + guess);
              out.push_back(std::move(r));
              return true;
            }
            if (chosen.error.empty()) chosen = std::move(r);
          }
        }
      }
      return false;
    };

    if (!repos.empty() && tryRepos(repos, true)) return out;

    // 原有兜底：按文件名（去扩展名）搜索仓库名
    {
      std::string stem = filePart;
      size_t dot = stem.rfind('.');
      if (dot != std::string::npos) stem = stem.substr(0, dot);
      for (const Site* s : reg_.active()) {
        std::string e;
        std::vector<std::string> f = searchSiteRepos(*s, stem, st_.token, cancel, &e);
        for (auto& id : f) pushUniqueRepo(repos, id);
        if (!f.empty()) break;
      }
    }
    if (!repos.empty() && tryRepos(repos, false)) return out;

    if (!chosen.error.empty()) {
      out.push_back(chosen);
      return out;
    }
    Resolved r;
    r.spec = spec;
    r.path = filePart;
    r.error = repos.empty() ? "无法根据文件名找到仓库，请使用 org/仓库/文件名"
                            : "在搜索到的仓库中未找到该文件";
    out.push_back(r);
    return out;
  }

  if (wildcard || filePart == "*") {
    std::string err;
    std::vector<FileEntry> files = listRepo(repoPart, rev, cancel, notes, &err);
    if (files.empty()) {
      // 回退：把 org/name 当作 "名称/文件"
      if (seg.size() == 2) {
        std::vector<std::string> repos;
        for (const Site* s : reg_.active()) {
          std::string e;
          std::vector<std::string> f = searchSiteRepos(*s, seg[0], st_.token, cancel, &e);
          for (auto& id : f)
            if (std::find(repos.begin(), repos.end(), id) == repos.end()) repos.push_back(id);
          if (!f.empty()) break;
        }
        for (auto& rid : repos) {
          std::string e2;
          std::vector<FileEntry> fl = listRepo(rid, "", cancel, nullptr, &e2);
          for (auto& f : fl) {
            if (u::iequals(u::baseName(f.path), seg[1])) {
              out.push_back(probeSources(spec, rid, rev, f.path, f.sha256, f.size, cancel, notes));
              return out;
            }
          }
        }
      }
      Resolved r;
      r.spec = spec;
      r.repo = repoPart;
      r.error = err.empty() ? "仓库中没有匹配的文件" : err;
      out.push_back(r);
      return out;
    }
    std::vector<std::string> globs = u::splitComma(st_.includeGlob);
    bool isDirAll = (filePart == "*");
    for (auto& f : files) {
      bool keep = isDirAll ? matchesInclude(f.path, globs) : u::wildcardMatch(filePart, f.path);
      if (!keep) continue;
      out.push_back(probeSources(spec, repoPart, rev, f.path, f.sha256, f.size, cancel, notes));
    }
    if (out.empty()) {
      Resolved r;
      r.spec = spec;
      r.repo = repoPart;
      r.error = "没有匹配的文件";
      out.push_back(r);
    }
    return out;
  }

  // 4) 明确的单个文件：顺带从文件列表里取站点提供的 sha256（用于下载后校验）
  std::string knownSha;
  {
    std::string e;
    std::vector<FileEntry> files = listRepo(repoPart, rev, cancel, nullptr, &e);
    for (auto& f : files) {
      if (u::iequals(f.path, filePart)) {
        knownSha = f.sha256;
        break;
      }
    }
  }
  out.push_back(probeSources(spec, repoPart, rev, filePart, knownSha, -1, cancel, notes));
  return out;
}
