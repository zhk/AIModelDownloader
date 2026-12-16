// config.h - settings.ini 读写（key = value，UTF-8，# 注释）
#pragma once

#include <string>
#include <utility>
#include <vector>

// 默认下载目录：exe 所在目录下的 downloads
std::string defaultDownloadDir();

struct Settings {
  std::string outDir = defaultDownloadDir();
  std::string token;
  std::string proxy;
  std::string proxyBypass;
  std::string userAgent;
  std::string sitesCsv = "hf,hf-mirror,modelscope";
  std::string includeGlob;  // 目录下载时的文件过滤，如 *.safetensors,*.gguf

  int threads = 8;
  int chunkMB = 512;  // 默认分块：大模型文件（≥ 几十 GB）少分几千块，界面与 .state 都清爽；
                      // 文件较小时 planChunks() 会按线程数自动细分，不会退化成单连接
  int connectTimeoutSec = 15;
  int readTimeoutSec = 45;
  int maxRetries = 6;
  int maxTimeSec = 0;      // >0: 到时间自动停止（可续传）

  bool resume = true;
  bool skipExisting = true;
  bool force = false;
  bool verifyTls = true;
  bool systemProxy = true;
  bool verifySha256 = true;
  bool treeLayout = false;  // 按 仓库/路径 保存
  // 下载前先比对本地文件的 sha256（台账 <下载目录>\sha256.txt + 每个文件旁的 .sha256.txt）：
  // 同样的内容不重复下载，换了名字也能靠硬链接/复制复用
  bool hashSkip = true;

  // 界面语言：auto = 跟随系统；zh-CN / en-US = 指定；lang\<代号>.ini 存在时也可以是那个代号
  std::string language = "auto";

  std::vector<std::string> recentDirs;  // 最近用过的下载目录（GUI 自动记录，用 | 分隔）
  std::string lastModels;               // 上次输入的模型（GUI 自动记录，用 | 分隔）

  std::vector<std::pair<std::string, std::string>> siteOverride;  // id -> resolve URL 模板
  std::vector<std::pair<std::string, std::string>> siteTree;      // id -> 文件列表 API 模板
  std::vector<std::pair<std::string, std::string>> siteSearch;    // id -> 搜索 API 模板

  long long chunkBytes() const;
};

struct Config {
  Settings s;
  std::string path;
  std::vector<std::string> errors;
  bool loaded = false;

  static std::string exeDir();
  static std::string defaultPath();
  bool load(const std::string& iniPath);
  std::string toText() const;  // 当前设置 -> ini 文本
  std::string sampleText() const;  // 默认设置模板
  bool saveTo(const std::string& iniPath) const;
};
