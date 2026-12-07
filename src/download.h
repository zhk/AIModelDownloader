// download.h - 多线程 / 多站点 分块下载引擎
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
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
  size_t fileCount() const { return jobs_.size(); }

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

  void requestCancel();
  // 停止/取消单个文件；discard=true 删除 .part/.state（取消），false 保留断点（停止）
  bool requestStopFile(size_t idx, bool discard = false);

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
  void workerLoop();
  bool downloadChunk(FileJob& f, size_t ci, int srcIdx, std::string* err);
  void finishFiles();
  bool verifyFile(FileJob& f, std::string* err);
  int pickSource(FileJob& f, size_t ci) const;
  void wakeWorkers();
  void cancelAllJobs();

  const Settings& st_;
  const SiteRegistry& reg_;
  std::vector<std::unique_ptr<FileJob>> jobs_;
  std::set<std::string> plannedOut_;

  std::mutex qMu_;
  std::condition_variable qCv_;
  std::deque<Task> q_;
  int remaining_ = 0;      // 未结束的分块任务数
  bool stopWorkers_ = false;
  int activeWorkers_ = 0;

  std::atomic<bool> cancel_{false};
  std::atomic<int> connections_{0};
  std::atomic<int> filesRunning_{0};
  u::SpeedMeter globalMeter_;
  std::atomic<int64_t> lastStateSaveMs_{0};
};
