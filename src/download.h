// download.h - 多线程 / 多站点 分块下载引擎
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "config.h"
#include "sites.h"
#include "util.h"

struct Chunk {
  long long start = 0;
  long long end = -1;  // 闭区间
  long long size = 0;
  long long done = 0;
  int state = 0;  // 0 等待 1 下载中 2 完成 3 失败
  int siteOrd = 0;
  int retries = 0;
  std::string lastError;
};

struct FileJob {
  Resolved res;
  std::string outPath;
  std::string partPath;
  std::string statePath;
  long long size = 0;
  long long chunkSize = 0;
  bool skipped = false;
  std::string skipReason;
  std::vector<Chunk> chunks;
  std::vector<char> srcBad;  // 站点被临时判定不可用（与 res.sources 对应）
  mutable std::mutex mu;     // 保护 chunks / srcBad
  std::atomic<long long> done{0};
  std::atomic<int> nDone{0};
  std::atomic<int> nFailed{0};
  std::atomic<int> nRunning{0};
  std::atomic<bool> complete{false};
  std::atomic<bool> failedFlag{false};
  std::atomic<bool> hashing{false};
  std::atomic<bool> shaOk{false};
  std::atomic<bool> cancelRequested{false};  // 该文件被停止/取消（中断在途请求）
  std::atomic<bool> canceledByUser{false};
  std::atomic<bool> discarded{false};        // 取消且已删除 .part/.state
  bool discardOnCancel = false;              // true=取消(删断点)，false=停止(留断点)
  std::string finalError;
  u::SpeedMeter meter;

  int totalChunks() const { return (int)chunks.size(); }
};

struct SnapChunk {
  int index = 0;
  int state = 0;
  long long done = 0;
  long long size = 0;
  std::string site;
  std::string err;
};

struct SnapFile {
  std::string name;      // 显示名（仓库/文件）
  std::string outPath;
  long long size = 0;
  long long done = 0;
  int total = 0;
  int completed = 0;
  int running = 0;
  int failedCount = 0;
  double speed = 0;
  bool complete = false;
  bool skipped = false;
  bool failed = false;
  bool hashing = false;
  bool shaOk = false;
  bool canceled = false;   // 用户停止/取消该文件
  bool discarded = false;  // 取消时已删除断点
  std::string sites;
  std::vector<SnapChunk> chunks;
  std::string error;
  std::string skipReason;
};

class Engine {
 public:
  Engine(const Settings& st, const SiteRegistry& reg);
  ~Engine();

  // 规划一个文件（解析结果 + 输出目录），返回 false 表示规划失败
  bool addFile(Resolved&& res, std::vector<std::string>* notes);
  // 从用户写法里拆出 "#sha256" 后缀（64 位十六进制，大小写不敏感），返回不含哈希的写法
  static std::string stripHashSpec(const std::string& spec, std::string* sha256);
  size_t fileCount() const {
    std::lock_guard<std::mutex> lk(jobsMu_);
    return jobs_.size();
  }

  // 开始下载；cancelRequested 为外部取消标志。返回 0 全部成功 / 1 有失败 / 130 被取消
  int run(const std::atomic<bool>* cancelRequested);

  // 界面快照
  SnapFile snapshot(size_t idx, size_t maxChunks) const;
  long long totalSize() const;
  long long totalDone() const;
  long long totalChunksDone() const;
  long long totalChunks() const;
  double totalSpeed() const;
  int activeConnections() const;
  bool cancelled() const { return cancel_.load(); }
  bool hasCanceledFiles() const;
  bool hasDiscardedFiles() const;
  int runningFiles() const;
  // 被“停止”且断点还在的文件数（>0 就表示可以用“继续”接着传）
  int stoppedFiles() const;
  // 带失败标记的文件数（run() 用它决定退出码，界面用它做提示）
  int failedFiles() const;
  // 被“取消”并且断点已经删掉的文件数（界面用它决定那一行显示“已取消”，也用来发现状态变了）
  int discardedFiles() const;

  void requestCancel();
  // 停止/取消单个文件；discard=true 删除 .part/.state（取消），false 保留断点（停止）
  bool requestStopFile(size_t idx, bool discard = false);
  // 某个文件是不是已经“取消”过（断点被删，只能重新添加任务）
  bool fileDiscarded(size_t idx) const;
  // run() 已结束的会话里，把"已停止/失败"的文件重新排队（断点还在就能续传）；成功返回排队数
  int requeueStoppedFiles();
  // 只继续某一个文件（右键菜单用）
  bool requeueStoppedFile(size_t idx);
  // 右键菜单“重新开始”：把已“取消（断点已删）”/ 失败 / 停止的文件清空断点、按原解析结果
  // 重新分块，从零再下一遍。会话还在收任务就立即塞回队列；已结束则由调用方再跑一次 run()。
  bool restartFile(size_t idx, std::vector<std::string>* notes);
  // 右键菜单“清除”：把已“取消（断点已删）”的文件从任务列表里删掉（不动磁盘上的文件）
  bool removeFile(size_t idx);
  // 该引擎当前没有 run() 在跑（可以继续排队）
  bool idle() const { return running_.load() == 0; }
  // 队列还在正常收任务：run() 在跑、而且监视循环还没收摊（stopWorkers_ 置位后
  // 再往里塞分块没人消费，这种“继续”会假装成功，界面会卡在下载中）
  bool queueAccepting() const;

 private:
  struct Task {
    int file = 0;
    int chunk = 0;
    int srcIdx = 0;
    int attempt = 0;
  };

  void planChunks(FileJob& f, std::vector<std::string>* notes);
  bool preallocPart(FileJob& f, std::string* err);
  bool loadState(FileJob& f);
  void saveState(FileJob& f);
  void saveStateAll();
  void srcBadResize(FileJob& f);
  int pickSourceLocked(FileJob& f, size_t ci);
  void queueAll();
  // 复位一个“已停止/失败”的文件（调用方持有 jobsMu_）；断点还在就返回 true
  bool requeueJobLocked(FileJob& f);
  // 会话还在跑时把没下完的分块塞回队列（调用方持有 jobsMu_）
  void pushChunksLocked(std::vector<std::pair<int, FileJob*>>& jobs);
  void workerLoop();
  bool downloadChunk(FileJob& f, size_t ci, int srcIdx, std::string* err);
  // 删掉某个文件的 .part/.state 并标记 discarded（已 discarded 则什么都不做）；
  // 只在该文件没有分块还在写的时候调用，否则 Windows 会拒绝删除打开中的文件
  void discardBreakpoint(FileJob& f);
  void finishFiles();
  bool verifyFile(FileJob& f, std::string* err);
  int pickSource(FileJob& f, size_t ci) const;
  void wakeWorkers();
  void cancelAllJobs();

  // ---------- sha256 复用（同样的内容不重复下载）----------
  // 阻塞计算一个文件的 sha256（小写十六进制），失败返回空串
  std::string hashFileAt(const std::string& utf8Path) const;
  // 判断本地已有文件能否直接跳过：1 = sha256 已确认一致，-1 = 确认不一致，
  // 0 = 无法确定（没给期望哈希 / 文件太大没算 / 台账里没有）
  int checkLocalSha256(FileJob& f, std::string* actual);
  // 载入 <下载目录>\sha256.txt、各文件旁的 .sha256.txt，并把目录里的本地文件哈希扫进台账
  void loadKnownSha256();
  void scanLocalHashes();
  // 台账只在第一次需要时载入（避免在界面线程构造 Engine 时扫描磁盘）
  void ensureLedger();
  // 台账里已经有同样 sha256 的本地文件：硬链接/复制过来，不用重新下载
  bool reuseFromLedger(FileJob& f, std::string* note);
  // 记下某个文件的 sha256（同时写 <输出文件>.sha256.txt，下次直接对比，不必再算）
  void recordKnownHash(const std::string& path, const std::string& hex);
  static std::string sidecarPathFor(const std::string& outPath);

  const Settings& st_;
  const SiteRegistry& reg_;
  std::vector<std::unique_ptr<FileJob>> jobs_;
  // 解析线程会在下载过程中不断 addFile，界面线程同时读快照；只用它保护 jobs_ 容器本身
  mutable std::mutex jobsMu_;
  std::set<std::string> plannedOut_;

  // sha256 台账：<输出路径（小写）> -> sha256（小写），来自 <下载目录>\sha256.txt、各文件旁的
  // .sha256.txt，以及本次运行里算过的哈希；用来跳过"内容已经相同、只是名字不同"的文件
  std::map<std::string, std::string> knownHash_;
  mutable std::mutex hashMu_;
  std::atomic<bool> ledgerReady_{false};

  mutable std::mutex qMu_;  // queueAccepting() 是 const，也要读 stopWorkers_
  std::condition_variable qCv_;
  std::deque<Task> q_;
  int remaining_ = 0;      // 未结束的分块任务数
  bool stopWorkers_ = false;
  int activeWorkers_ = 0;
  // run() 的重入次数：GUI 里"继续"会在 run() 结束后再跑一遍，排队只允许在空闲时做
  std::atomic<int> running_{0};

  std::atomic<bool> cancel_{false};
  std::atomic<int> connections_{0};
  std::atomic<int> filesRunning_{0};
  u::SpeedMeter globalMeter_;
  std::atomic<int64_t> lastStateSaveMs_{0};
};
