// sites.h - 模型站点定义、探测、文件列表与解析
#pragma once

#include <atomic>
#include <map>
#include <string>
#include <vector>

#include "config.h"

struct Site {
  std::string id;
  std::string label;
  std::string resolveTpl;  // {repo} {rev} {path}
  std::string treeTpl;     // {repo} {rev}
  std::string searchTpl;   // {q}
  std::string kind;        // hf | modelscope | generic
  std::string defaultRev = "main";
  bool enabled = true;
};

class SiteRegistry {
 public:
  static std::vector<Site> builtin();
  void configure(const Settings& st);

  std::vector<Site> sites;
  std::vector<const Site*> active() const;
  const Site* find(const std::string& id) const;
  Site* findMut(const std::string& id);

  std::string resolveUrl(const Site& s, const std::string& repo, const std::string& rev,
                         const std::string& path) const;
  std::string treeUrl(const Site& s, const std::string& repo, const std::string& rev) const;
  std::string searchUrl(const Site& s, const std::string& q) const;
};

struct Probe {
  std::string url;
  std::string error;
  long long status = 0;
  long long size = -1;
  bool ranges = false;
  bool cancelled = false;
  std::string detail;  // 错误摘要（含状态码）
  bool ok() const { return error.empty() && size > 0; }
};

// 用 Range: bytes=0-0 探测大小与是否支持分块
Probe probeUrl(const std::string& url, const std::string& token, const std::atomic<bool>* cancel);

struct FileEntry {
  std::string path;
  long long size = -1;
  std::string sha256;
  std::string siteId;
};

std::vector<FileEntry> listSiteFiles(const Site& s, const std::string& repo, const std::string& rev,
                                     const std::string& token, const std::atomic<bool>* cancel,
                                     std::string* err);

std::vector<std::string> searchSiteRepos(const Site& s, const std::string& q, const std::string& token,
                                         const std::atomic<bool>* cancel, std::string* err);

struct Source {
  std::string siteId;
  std::string label;
  std::string url;
  std::string rev;
  std::string error;
  std::string sha256;
  long long status = 0;
  long long size = -1;
  bool ranges = false;
  int priority = 0;
};

struct Resolved {
  std::string spec;    // 用户输入
  std::string repo;    // org/name
  std::string rev;     // 可为空 -> 使用站点默认
  std::string path;    // 仓库内文件路径
  std::string sha256;  // 站点提供的校验值
  long long size = -1;
  std::vector<Source> sources;
  std::string error;
  bool skipped = false;
  std::string skipReason;

  bool ok() const { return error.empty() && !sources.empty(); }
  std::string fileName() const;
};

class Resolver {
 public:
  Resolver(const SiteRegistry& reg, const Settings& st);

  // spec 可能是: 完整 URL / org/repo/path/to/file.ext / org/repo（整仓） / 通配符 / 纯文件名
  std::vector<Resolved> resolve(const std::string& spec, const std::atomic<bool>* cancel,
                                std::vector<std::string>* notes);

  std::string revOverride;  // --rev：spec 中未写 @rev 时使用

 private:
  Resolved probeSources(const std::string& spec, const std::string& repo, const std::string& rev,
                        const std::string& path, const std::string& knownSha, long long knownSize,
                        const std::atomic<bool>* cancel, std::vector<std::string>* notes);
  std::vector<FileEntry> listRepo(const std::string& repo, const std::string& rev,
                                  const std::atomic<bool>* cancel, std::vector<std::string>* notes,
                                  std::string* err);
  bool hasTreeApi(const Site& s) const;

  const SiteRegistry& reg_;
  const Settings& st_;
  std::map<std::string, std::vector<FileEntry>> listCache_;
};
