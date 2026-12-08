// config.cpp
#include "config.h"

#include "util.h"

#include <windows.h>

#include <cstdlib>

long long Settings::chunkBytes() const {
  long long mb = chunkMB < 1 ? 1 : chunkMB;
  if (mb > 4096) mb = 4096;
  return mb * 1024 * 1024;
}

static bool toBool(const std::string& v, bool def) {
  std::string t = u::lower(u::trim(v));
  if (t.empty()) return def;
  if (t == "1" || t == "true" || t == "yes" || t == "on" || t == "y") return true;
  if (t == "0" || t == "false" || t == "no" || t == "off" || t == "n") return false;
  return def;
}

static int toInt(const std::string& v, int def, std::vector<std::string>& err, const std::string& key) {
  std::string t = u::trim(v);
  if (t.empty()) return def;
  char* end = nullptr;
  long x = strtol(t.c_str(), &end, 10);
  if (end == t.c_str() || (end && *end)) {
    err.push_back("设置项 " + key + " 不是整数: " + t);
    return def;
  }
  return (int)x;
}

// recent_dirs / last_models 这类列表值用 | 分隔（Windows 路径中不会出现 |）
static std::vector<std::string> splitPipe(const std::string& v) {
  std::vector<std::string> out;
  for (auto& p : u::split(v, '|', false)) {
    std::string t = u::trim(p);
    if (!t.empty()) out.push_back(t);
  }
  return out;
}

static std::string joinPipe(const std::vector<std::string>& v) {
  std::string s;
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) s += "|";
    s += v[i];
  }
  return s;
}

std::string Config::exeDir() {
  wchar_t buf[4096];
  DWORD n = GetModuleFileNameW(nullptr, buf, (DWORD)(sizeof(buf) / sizeof(wchar_t)));
  if (n == 0 || n >= (DWORD)(sizeof(buf) / sizeof(wchar_t))) return std::string();
  std::string p = u::wideToUtf8(std::wstring(buf, n));
  return u::dirName(p);
}

std::string Config::defaultPath() {
  std::string d = exeDir();
  if (d.empty()) d = ".";
  return u::pathJoin(d, "settings.ini");
}

std::string defaultDownloadDir() {
  std::string d = Config::exeDir();
  if (d.empty()) d = ".";
  return u::pathJoin(d, "downloads");
}

bool Config::load(const std::string& iniPath) {
  path = iniPath;
  std::string text;
  if (!u::readFileAll(iniPath, text)) return false;
  loaded = true;
  // 去掉 UTF-8 BOM
  if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
      (unsigned char)text[2] == 0xBF)
    text.erase(0, 3);

  Settings& st = s;
  for (auto& raw : u::split(text, '\n', true)) {
    std::string line = u::trim(raw);
    if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
    size_t eq = line.find('=');
    if (eq == std::string::npos) continue;
    std::string key = u::lower(u::trim(line.substr(0, eq)));
    std::string val = u::trim(line.substr(eq + 1));
    if (val.size() >= 2 && ((val.front() == '"' && val.back() == '"') || (val.front() == '\'' && val.back() == '\'')))
      val = val.substr(1, val.size() - 2);
    size_t hash = val.find(" #");
    if (hash != std::string::npos) val = u::trim(val.substr(0, hash));

    if (key == "out_dir" || key == "outdir") st.outDir = val;
    else if (key == "token" || key == "hf_token") st.token = val;
    else if (key == "proxy") st.proxy = val;
    else if (key == "proxy_bypass") st.proxyBypass = val;
    else if (key == "user_agent") st.userAgent = val;
    else if (key == "sites") st.sitesCsv = val;
    else if (key == "include") st.includeGlob = val;
    else if (key == "threads") st.threads = toInt(val, st.threads, errors, key);
    else if (key == "chunk_mb") st.chunkMB = toInt(val, st.chunkMB, errors, key);
    else if (key == "connect_timeout_sec") st.connectTimeoutSec = toInt(val, st.connectTimeoutSec, errors, key);
    else if (key == "read_timeout_sec") st.readTimeoutSec = toInt(val, st.readTimeoutSec, errors, key);
    else if (key == "max_retries") st.maxRetries = toInt(val, st.maxRetries, errors, key);
    else if (key == "max_chunk_lines") st.maxChunkLines = toInt(val, st.maxChunkLines, errors, key);
    else if (key == "max_time_sec") st.maxTimeSec = toInt(val, st.maxTimeSec, errors, key);
    else if (key == "resume") st.resume = toBool(val, st.resume);
    else if (key == "skip_existing") st.skipExisting = toBool(val, st.skipExisting);
    else if (key == "force") st.force = toBool(val, st.force);
    else if (key == "verify_tls") st.verifyTls = toBool(val, st.verifyTls);
    else if (key == "system_proxy") st.systemProxy = toBool(val, st.systemProxy);
    else if (key == "ascii_ui") st.asciiUi = toBool(val, st.asciiUi);
    else if (key == "ui_color") st.uiColor = toBool(val, st.uiColor);
    else if (key == "verify_sha256") st.verifySha256 = toBool(val, st.verifySha256);
    else if (key == "hash_skip") st.hashSkip = toBool(val, st.hashSkip);
    else if (key == "tree_layout") st.treeLayout = toBool(val, st.treeLayout);
    else if (key == "recent_dirs") st.recentDirs = splitPipe(val);
    else if (key == "last_models") st.lastModels = val;
    else if (u::startsWith(key, "site.") && key.size() > 5) {
      // site.<站点id> = 下载 URL 模板；site.<站点id>.tree = 文件列表 API；.search = 搜索 API
      std::string rest = key.substr(5);
      if (u::endsWith(rest, ".tree") && rest.size() > 5)
        st.siteTree.emplace_back(rest.substr(0, rest.size() - 5), val);
      else if (u::endsWith(rest, ".search") && rest.size() > 7)
        st.siteSearch.emplace_back(rest.substr(0, rest.size() - 7), val);
      else
        st.siteOverride.emplace_back(rest, val);
    } else if (u::startsWith(key, "tree.") && key.size() > 5) {
      st.siteTree.emplace_back(key.substr(5), val);
    } else if (u::startsWith(key, "search.") && key.size() > 7) {
      st.siteSearch.emplace_back(key.substr(7), val);
    } else {
      errors.push_back("未知设置项: " + key);
    }
  }
  return true;
}

// 把当前设置序列化成带注释的 ini 文本（键名与 load() 对应）
static std::string serialize(const Settings& st) {
  std::string t;
  auto num = [&](const char* k, int v) { t += std::string(k) + " = " + std::to_string(v) + "\n"; };
  auto flag = [&](const char* k, bool v) { t += std::string(k) + " = " + (v ? "1" : "0") + "\n"; };
  auto str = [&](const char* k, const std::string& v) { t += std::string(k) + " = " + v + "\n"; };

  t += "# AI 模型多站点分块下载器 配置文件 (UTF-8)\n";
  t += "# 可直接编辑；值中的 # 前有一个空格时视为注释。\n\n";
  t += "# 模型保存目录\n";
  str("out_dir", st.outDir);
  t += "\n# 并发线程数（同时也是同时进行下载的分块数）\n";
  num("threads", st.threads);
  t += "# 每个分块大小（MB）。太小会增加请求数，太大不利于多站点均分\n";
  num("chunk_mb", st.chunkMB);
  t += "\n# 启用的站点，逗号分隔：hf,hf-mirror,modelscope（可自行叠加）\n";
  str("sites", st.sitesCsv);
  t += "# 需要登录/授权的私有或已同意协议模型的 token（也可用环境变量 HF_TOKEN）\n";
  str("token", st.token);
  t += "\n# 网络\n";
  num("connect_timeout_sec", st.connectTimeoutSec);
  num("read_timeout_sec", st.readTimeoutSec);
  num("max_retries", st.maxRetries);
  flag("system_proxy", st.systemProxy);
  t += "# 手动指定代理（留空表示使用系统代理），例：http://127.0.0.1:7890\n";
  str("proxy", st.proxy);
  str("proxy_bypass", st.proxyBypass);
  flag("verify_tls", st.verifyTls);
  if (!st.userAgent.empty()) str("user_agent", st.userAgent);
  t += "\n# 断点续传 / 跳过已存在文件 / 覆盖\n";
  flag("resume", st.resume);
  flag("skip_existing", st.skipExisting);
  flag("force", st.force);
  t += "# 下载完成后是否用站点提供的 sha256 校验\n";
  flag("verify_sha256", st.verifySha256);
  t += "# 是否按 仓库/路径 建立子目录保存\n";
  flag("tree_layout", st.treeLayout);
  t += "# 下载前用 sha256 台账比对本地文件：同样的内容不重复下载（换名也可硬链接复用），\n"
       "# 台账是下载目录下的 sha256.txt 与每个文件旁的 <文件名>.sha256.txt\n";
  flag("hash_skip", st.hashSkip);
  t += "# 最近用过的下载目录（界面自动记录，用 | 分隔，最多 8 个）\n";
  str("recent_dirs", joinPipe(st.recentDirs));
  t += "# 上次输入的模型（界面自动记录，用 | 分隔）\n";
  str("last_models", st.lastModels);
  t += "\n# 界面：每个文件显示的分块行数；纯 ASCII 界面；颜色；>0 表示到时间自动停止\n";
  num("max_chunk_lines", st.maxChunkLines);
  flag("ascii_ui", st.asciiUi);
  flag("ui_color", st.uiColor);
  num("max_time_sec", st.maxTimeSec);
  t += "\n# 目录下载时的文件过滤（逗号分隔的通配符），留空 = 模型权重+配置全部下载\n";
  str("include", st.includeGlob);
  t += "\n# 自定义站点：site.<站点名> = 下载地址模板，占位符 {repo} {rev} {path}\n";
  t += "# 例：site.mymirror = https://mirror.example.com/{repo}/resolve/{rev}/{path}\n";
  t += "# 自定义站点的文件列表/搜索 API（可选）：site.<站点名>.tree / site.<站点名>.search\n";
  for (auto& kv : st.siteOverride) str(("site." + kv.first).c_str(), kv.second);
  for (auto& kv : st.siteTree) str(("site." + kv.first + ".tree").c_str(), kv.second);
  for (auto& kv : st.siteSearch) str(("site." + kv.first + ".search").c_str(), kv.second);
  return t;
}

std::string Config::toText() const { return serialize(s); }

std::string Config::sampleText() const { return serialize(Settings{}); }

bool Config::saveTo(const std::string& iniPath) const {
  std::string dir = u::dirName(iniPath);
  if (!dir.empty()) u::makeDirs(dir);
  return u::writeFileAtomic(iniPath, toText());
}
