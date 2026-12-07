// download.cpp - 分块下载引擎
#include "download.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <thread>

#include "http.h"
#include "json.h"
#include "log.h"

namespace {

std::string lastWinErr() {
  DWORD e = GetLastError();
  wchar_t* msg = nullptr;
  DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                               FORMAT_MESSAGE_IGNORE_INSERTS,
                           nullptr, e, 0, (LPWSTR)&msg, 0, nullptr);
  std::string s;
  if (n && msg) {
    s = u::trim(u::wideToUtf8(std::wstring(msg, n)));
    LocalFree(msg);
  }
  char b[24];
  snprintf(b, sizeof(b), "0x%08X", (unsigned)e);
  return std::string(b) + (s.empty() ? std::string() : (" " + s));
}

}  // namespace

Engine::Engine(const Settings& st, const SiteRegistry& reg) : st_(st), reg_(reg) {}

Engine::~Engine() {}

void Engine::cancelAllJobs() {
  cancel_.store(true);
  for (auto& j : jobs_) j->cancelRequested.store(true);
  qCv_.notify_all();
}

void Engine::requestCancel() { cancelAllJobs(); }

bool Engine::requestStopFile(size_t idx, bool discard) {
  if (idx >= jobs_.size()) return false;
  FileJob& f = *jobs_[idx];
  if (f.skipped || f.complete.load() || f.cancelRequested.load()) return false;
  f.cancelRequested.store(true);
  f.discardOnCancel = discard;
  f.canceledByUser.store(true);
  {
    // 把还没开始的任务从队列摘掉；已经在下载的块由 HTTP cancel 中断
    std::lock_guard<std::mutex> lk(qMu_);
    for (auto it = q_.begin(); it != q_.end();) {
      if (it->file == (int)idx) {
        it = q_.erase(it);
        --remaining_;
      } else {
        ++it;
      }
    }
  }
  qCv_.notify_all();
  lg::warn(f.res.fileName() + (discard ? " 已请求取消（将删除断点）" : " 已请求停止（保留断点）"));
  return true;
}

bool Engine::addFile(Resolved&& res, std::vector<std::string>* notes) {
  std::unique_ptr<FileJob> up = std::make_unique<FileJob>();
  up->res = std::move(res);
  FileJob& f = *up;

  if (f.res.size <= 0) {
    if (notes) notes->push_back("无法确定大小，跳过: " + f.res.spec);
    return false;
  }

  std::string name = f.res.fileName();
  if (name.empty()) name = "model.bin";
  std::string rel = name;
  if (st_.treeLayout && !f.res.repo.empty()) {
    std::string p = f.res.path.empty() ? name : f.res.path;
    rel = u::replaceAll(f.res.repo, "/", "\\") + "\\" + u::replaceAll(p, "/", "\\");
  }
  std::string out = u::pathJoin(st_.outDir, rel);
  if (plannedOut_.count(u::lower(out))) {
    // 名称冲突：改用仓库子目录
    if (!f.res.repo.empty()) {
      std::string p = f.res.path.empty() ? name : f.res.path;
      out = u::pathJoin(st_.outDir, u::replaceAll(f.res.repo, "/", "\\") + "\\" + u::replaceAll(p, "/", "\\"));
    } else {
      std::string base = u::dirName(name);
      std::string ext = name.size() > 4 ? name.substr(name.size() - 4) : "";
      out = u::pathJoin(st_.outDir, (base.empty() ? name : base) + "-" + std::to_string(jobs_.size() + 1) + ext);
    }
    if (notes) notes->push_back("文件名冲突，改用: " + out);
  }
  plannedOut_.insert(u::lower(out));

  f.outPath = out;
  f.partPath = out + ".part";
  f.statePath = out + ".state";
  f.size = f.res.size;

  if (!st_.force && st_.skipExisting && u::fileExists(out)) {
    if (u::fileSize(out) == f.size) {
      f.skipped = true;
      f.skipReason = "文件已存在";
      f.complete = true;
      f.done = f.size;
      jobs_.push_back(std::move(up));
      if (notes) notes->push_back("已存在，跳过: " + name);
      return true;
    }
    if (notes) notes->push_back("已存在但大小不符，重新下载: " + name);
    DeleteFileW(u::utf8ToWide(out).c_str());
  }

  srcBadResize(f);
  planChunks(f, notes);
  jobs_.push_back(std::move(up));
  return true;
}

void Engine::srcBadResize(FileJob& f) { f.srcBad.assign(std::max<size_t>(1, f.res.sources.size()), 0); }

void Engine::planChunks(FileJob& f, std::vector<std::string>* notes) {
  long long size = f.size;
  bool anyRange = false;
  for (auto& s : f.res.sources)
    if (s.ranges) anyRange = true;

  long long cs = st_.chunkBytes();
  if (!anyRange) {
    cs = size;
    if (notes) notes->push_back("站点不支持 Range 分块，整文件单线程下载");
  } else if (size < 4ll * 1024 * 1024) {
    cs = size;  // 小文件不分块
  } else {
    long long n = (size + cs - 1) / cs;
    if (n > 4096) cs = (size + 4095) / 4096;
    // 文件很大但线程多时，适当增大块数以便多站点均分
    long long wantBlocks = std::max<long long>(st_.threads * 3, 6);
    if (n < wantBlocks && size / wantBlocks >= 1024 * 1024) cs = size / wantBlocks;
  }
  f.chunkSize = cs > 0 ? cs : size;

  long long n = (size + f.chunkSize - 1) / f.chunkSize;
  if (n < 1) n = 1;
  f.chunks.resize((size_t)n);
  for (long long i = 0; i < n; ++i) {
    Chunk& c = f.chunks[(size_t)i];
    c.start = i * f.chunkSize;
    c.end = std::min(size - 1, (i + 1) * f.chunkSize - 1);
    c.size = c.end - c.start + 1;
    c.siteOrd = (int)i % std::max<size_t>(1, f.res.sources.size());
  }

  bool resumed = false;
  if (st_.resume) {
    if (u::fileExists(f.partPath) && u::fileSize(f.partPath) == size) resumed = loadState(f);
    else
      DeleteFileW(u::utf8ToWide(f.statePath).c_str());
  } else {
    DeleteFileW(u::utf8ToWide(f.statePath).c_str());
    DeleteFileW(u::utf8ToWide(f.partPath).c_str());
  }

  std::string err;
  if (!preallocPart(f, &err)) {
    if (notes) notes->push_back("创建下载文件失败: " + f.partPath + " (" + err + ")");
    f.failedFlag = true;
    f.finalError = err;
    return;
  }
  if (resumed && notes) {
    notes->push_back("续传: " + f.res.fileName() + " 已完成 " + std::to_string(f.nDone.load()) + "/" +
                     std::to_string(f.chunks.size()) + " 块");
  }
}

bool Engine::preallocPart(FileJob& f, std::string* err) {
  std::string dir = u::dirName(f.partPath);
  if (!dir.empty() && !u::makeDirs(dir)) {
    *err = "无法创建目录 " + dir;
    return false;
  }
  HANDLE h = CreateFileW(u::utf8ToWide(f.partPath).c_str(), GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    *err = lastWinErr();
    return false;
  }
  LARGE_INTEGER off;
  off.QuadPart = f.size;
  LARGE_INTEGER tmp{};
  if (!SetFilePointerEx(h, off, &tmp, FILE_BEGIN) || !SetEndOfFile(h)) {
    *err = "预分配空间失败 " + lastWinErr();
    CloseHandle(h);
    return false;
  }
  CloseHandle(h);
  return true;
}

bool Engine::loadState(FileJob& f) {
  std::string txt;
  if (!u::readFileAll(f.statePath, txt)) return false;
  js::Value root;
  if (!js::parse(txt, root)) return false;
  const js::Value* sz = root.at("size");
  const js::Value* cs = root.at("chunk");
  const js::Value* arr = root.at("chunks");
  if (!sz || !arr || (long long)sz->asNum(-1) != f.size) return false;
  if (cs && (long long)cs->asNum(-1) != f.chunkSize) return false;
  const std::vector<js::Value>* list = arr->asArr();
  if (!list) return false;
  bool any = false;
  for (auto& e : *list) {
    const std::vector<js::Value>* p = e.asArr();
    if (!p || p->size() < 2) continue;
    size_t idx = (size_t)p->at(0).asNum(-1);
    int state = (int)p->at(1).asNum(0);
    long long done = p->size() >= 3 ? (long long)p->at(2).asNum(0) : 0;
    if (idx >= f.chunks.size()) continue;
    if (state == 2) {
      f.chunks[idx].state = 2;
      f.chunks[idx].done = f.chunks[idx].size;
      f.done += f.chunks[idx].size;
      ++f.nDone;
      any = true;
    } else if (done > 0 && done < f.chunks[idx].size) {
      // 中断时正在下载的分块：已写入磁盘的字节可以直接复用，从断点继续
      f.chunks[idx].done = done;
      f.done += done;
      any = true;
    }
  }
  return any;
}

void Engine::saveState(FileJob& f) {
  if (f.chunks.empty()) return;
  std::string s = "{\"v\":1,\"size\":" + std::to_string(f.size) + ",\"chunk\":" + std::to_string(f.chunkSize) +
                  ",\"chunks\":[";
  std::lock_guard<std::mutex> lk(f.mu);
  for (size_t i = 0; i < f.chunks.size(); ++i) {
    if (i) s += ",";
    const Chunk& c = f.chunks[i];
    int st = c.state == 2 ? 2 : 0;
    long long done = st == 2 ? c.size : c.done;
    s += "[" + std::to_string(i) + "," + std::to_string(st) + "," + std::to_string(done) + "]";
  }
  s += "]}";
  u::writeFileAtomic(f.statePath, s);
}

void Engine::saveStateAll() {
  for (auto& j : jobs_) {
    // 用户点了“取消选中”的文件不能再把 .state 写回来
    if (j->skipped || j->complete || j->discarded || (j->discardOnCancel && j->cancelRequested)) continue;
    saveState(*j);
  }
}

int Engine::pickSourceLocked(FileJob& f, size_t ci) {
  int n = (int)f.res.sources.size();
  if (n == 0) return -1;
  int start = f.chunks[ci].siteOrd % n;
  if (start < 0) start = 0;
  // 优先：未判定失败的站点，且能胜任该分块（不支持 Range 的站点只能下整文件）
  for (int k = 0; k < n; ++k) {
    int idx = (start + k) % n;
    if (idx < (int)f.srcBad.size() && f.srcBad[idx]) continue;
    if (!f.res.sources[idx].ranges && f.chunks[ci].start != 0) continue;
    return idx;
  }
  for (int k = 0; k < n; ++k) {
    int idx = (start + k) % n;
    if (idx < (int)f.srcBad.size() && f.srcBad[idx]) continue;
    return idx;
  }
  return -1;
}

void Engine::queueAll() {
  std::lock_guard<std::mutex> lk(qMu_);
  for (size_t fi = 0; fi < jobs_.size(); ++fi) {
    FileJob& f = *jobs_[fi];
    if (f.skipped || f.failedFlag) continue;
    std::lock_guard<std::mutex> fl(f.mu);
    for (size_t ci = 0; ci < f.chunks.size(); ++ci) {
      if (f.chunks[ci].state == 2) continue;
      int src = pickSourceLocked(f, ci);
      if (src < 0) {
        f.chunks[ci].state = 3;
        f.chunks[ci].lastError = "没有可用站点";
        ++f.nFailed;
        continue;
      }
      Task t;
      t.file = (int)fi;
      t.chunk = (int)ci;
      t.srcIdx = src;
      t.attempt = 0;
      q_.push_back(t);
      ++remaining_;
    }
  }
}

bool Engine::downloadChunk(FileJob& f, size_t ci, int srcIdx, std::string* err) {
  if (srcIdx < 0 || srcIdx >= (int)f.res.sources.size()) {
    *err = "没有可用站点";
    return false;
  }
  Source& s = f.res.sources[srcIdx];

  long long baseDone = 0, start = 0, end = 0;
  {
    std::lock_guard<std::mutex> lk(f.mu);
    Chunk& c = f.chunks[ci];
    baseDone = c.done;
    start = c.start + c.done;
    end = c.end;
  }
  if (start > end) return true;

  bool useRange = s.ranges;
  if (!useRange && start != 0) {
    *err = "该站点不支持 Range，不能下载该分块";
    return false;
  }
  if (!useRange) end = f.size - 1;

  HANDLE h = CreateFileW(u::utf8ToWide(f.partPath).c_str(), GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    *err = "打开 .part 文件失败 " + lastWinErr();
    return false;
  }

  http::Request rq;
  rq.url = s.url;
  rq.decompress = false;
  rq.cancel = &f.cancelRequested;  // 全局停止会同步置位所有文件；这里支持单文件停止/取消
  if (useRange) {
    rq.rangeStart = start;
    rq.rangeEnd = end;
  }
  if (!st_.token.empty()) rq.headers.push_back("Authorization: Bearer " + st_.token);

  long long written = 0;
  bool writeFailed = false;
  std::string werr;

  auto cb = [&](const char* data, size_t len, long long off) -> bool {
    if (cancel_.load() || f.cancelRequested.load()) return false;
    LARGE_INTEGER li;
    li.QuadPart = off;
    if (!SetFilePointerEx(h, li, nullptr, FILE_BEGIN)) {
      writeFailed = true;
      werr = "定位写入位置失败 " + lastWinErr();
      return false;
    }
    DWORD wr = 0;
    if (!WriteFile(h, data, (DWORD)len, &wr, nullptr) || wr != (DWORD)len) {
      writeFailed = true;
      werr = "写入失败 " + lastWinErr();
      return false;
    }
    written += (long long)len;
    f.done += (long long)len;
    globalMeter_.add((long long)len);
    f.meter.add((long long)len);
    std::lock_guard<std::mutex> lk(f.mu);
    f.chunks[ci].done = baseDone + written;
    return true;
  };

  ++connections_;
  ++f.nRunning;
  http::Response r = http::send(rq, cb);
  --f.nRunning;
  --connections_;
  CloseHandle(h);

  long long expected = end - start + 1;
  if (writeFailed) {
    *err = werr;
    return false;
  }
  if (cancel_.load() || f.cancelRequested.load()) {
    *err = "已取消";
    return false;
  }
  if (r.status == 401 || r.status == 403 || r.status == 404) {
    std::lock_guard<std::mutex> lk(f.mu);
    if (srcIdx < (int)f.srcBad.size()) f.srcBad[srcIdx] = 1;
  }
  if (!r.error.empty()) {
    *err = r.error;
    if (r.status > 0) *err = "HTTP " + std::to_string(r.status) + " " + r.error;
    return false;
  }
  if (r.status != 200 && r.status != 206) {
    *err = "HTTP " + std::to_string(r.status) + " (期望 200/206)";
    return false;
  }
  if (written != expected) {
    *err = "数据不完整: 收到 " + std::to_string(written) + " / 需要 " + std::to_string(expected);
    return false;
  }
  return true;
}

void Engine::workerLoop() {
  for (;;) {
    Task t;
    {
      std::unique_lock<std::mutex> lk(qMu_);
      qCv_.wait(lk, [&] { return stopWorkers_ || cancel_.load() || !q_.empty(); });
      if (stopWorkers_ || cancel_.load()) return;
      t = q_.front();
      q_.pop_front();
    }
    if (t.file < 0 || t.file >= (int)jobs_.size()) continue;
    FileJob& f = *jobs_[(size_t)t.file];
    if (f.cancelRequested.load()) {
      // 与 requestStopFile 的清队列存在竞争：任务已出队时在这里补扣计数
      std::lock_guard<std::mutex> lk(qMu_);
      --remaining_;
      continue;
    }

    {
      std::lock_guard<std::mutex> lk(f.mu);
      if (t.chunk >= (int)f.chunks.size()) continue;
      f.chunks[t.chunk].state = 1;
      f.chunks[t.chunk].siteOrd = t.srcIdx;
    }

    std::string err;
    bool ok = downloadChunk(f, (size_t)t.chunk, t.srcIdx, &err);

    bool terminal = false;
    bool requeue = false;
    Task nt = t;
    {
      std::lock_guard<std::mutex> lk(f.mu);
      Chunk& c = f.chunks[(size_t)t.chunk];
      if (ok) {
        c.state = 2;
        c.done = c.size;
        c.lastError.clear();
        ++f.nDone;
        terminal = true;
      } else if (cancel_.load() || f.cancelRequested.load()) {
        c.state = 0;
        terminal = true;  // 任务不再重试，保留已完成分块的断点
      } else {
        c.lastError = err;
        ++c.retries;
        int next = -1;
        int n = (int)f.res.sources.size();
        for (int k = 1; k <= n; ++k) {
          int idx = (t.srcIdx + k) % n;
          bool bad = idx < (int)f.srcBad.size() && f.srcBad[idx];
          bool rangeOk = f.res.sources[idx].ranges || c.start == 0;
          if (!bad && rangeOk) {
            next = idx;
            break;
          }
        }
        if (c.retries > st_.maxRetries || next < 0) {
          c.state = 3;
          ++f.nFailed;
          f.failedFlag = true;
          terminal = true;
          lg::error(f.res.fileName() + " 分块 #" + std::to_string(t.chunk) + " 失败: " + err);
        } else {
          c.state = 0;
          c.siteOrd = next;
          nt.srcIdx = next;
          ++nt.attempt;
          requeue = true;
          lg::warn(f.res.fileName() + " 分块 #" + std::to_string(t.chunk) + " 出错(" + err + ")，改用 " +
                   f.res.sources[next].label + " 重试 " + std::to_string(c.retries));
        }
      }
    }

    if (requeue) {
      int waitMs = std::min(8000, 400 * (1 + nt.attempt));
      int64_t until = u::nowMs() + waitMs;
      while (u::nowMs() < until && !cancel_.load() && !f.cancelRequested.load())
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    {
      std::lock_guard<std::mutex> lk(qMu_);
      if (requeue && !cancel_.load() && !f.cancelRequested.load() && !stopWorkers_) {
        q_.push_back(nt);
      } else if (terminal) {
        --remaining_;
      }
      qCv_.notify_all();
    }
  }
}

int Engine::run(const std::atomic<bool>* cancelRequested) {
  queueAll();
  if (remaining_ <= 0) {
    finishFiles();
    int bad = 0;
    for (auto& j : jobs_)
      if (j->failedFlag) ++bad;
    return bad ? 1 : 0;
  }

  int nw = st_.threads;
  if (nw < 1) nw = 1;
  if (nw > 64) nw = 64;
  std::vector<std::thread> workers;
  for (int i = 0; i < nw; ++i) workers.emplace_back([this] { workerLoop(); });

  int64_t deadline = st_.maxTimeSec > 0 ? u::nowMs() + (int64_t)st_.maxTimeSec * 1000 : 0;
  int64_t lastSave = u::nowMs();
  {
    std::unique_lock<std::mutex> lk(qMu_);
    while (remaining_ > 0 && !cancel_.load()) {
      qCv_.wait_for(lk, std::chrono::milliseconds(250));
      lk.unlock();
      if (cancelRequested && cancelRequested->load()) {
        lg::info("收到取消请求，正在停止…");
        cancelAllJobs();
      }
      if (deadline && u::nowMs() >= deadline) {
        lg::warn("已达到 --max-time 时限，停止（分块进度已保存，可续传）");
        cancelAllJobs();
      }
      if (u::nowMs() - lastSave > 5000) {
        saveStateAll();
        lastSave = u::nowMs();
      }
      lk.lock();
    }
    stopWorkers_ = true;
    qCv_.notify_all();
  }
  for (auto& t : workers) t.join();

  finishFiles();
  saveStateAll();

  if (cancel_.load() || hasCanceledFiles()) return 130;
  int bad = 0;
  for (auto& j : jobs_)
    if (j->failedFlag) ++bad;
  return bad ? 1 : 0;
}

void Engine::finishFiles() {
  for (auto& j : jobs_) {
    FileJob& f = *j;
    if (f.skipped || f.complete) continue;
    if (f.cancelRequested.load()) {
      f.canceledByUser.store(true);
      if (f.discardOnCancel) {
        DeleteFileW(u::utf8ToWide(f.partPath).c_str());
        DeleteFileW(u::utf8ToWide(f.statePath).c_str());
        f.discarded.store(true);
        lg::warn("已取消并删除断点: " + f.res.fileName());
      } else {
        saveState(f);
        lg::warn("已停止，保留断点可续传: " + f.res.fileName());
      }
      continue;
    }
    bool allDone = (size_t)f.nDone.load() == f.chunks.size();
    if (!allDone) {
      if (!cancel_.load() && !f.failedFlag) {
        f.failedFlag = true;
        f.finalError = "分块未完成";
      }
      continue;
    }
    std::string partW = f.partPath;
    if (!MoveFileExW(u::utf8ToWide(partW).c_str(), u::utf8ToWide(f.outPath).c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      std::string e = "重命名 .part 失败 " + lastWinErr();
      f.failedFlag = true;
      f.finalError = e;
      lg::error(f.res.fileName() + ": " + e);
      continue;
    }
    DeleteFileW(u::utf8ToWide(f.statePath).c_str());
    f.complete = true;
    long long onDisk = u::fileSize(f.outPath);
    if (onDisk != f.size) {
      std::string e = "大小不符: " + std::to_string(onDisk) + " / " + std::to_string(f.size);
      f.failedFlag = true;
      f.finalError = e;
      lg::error(f.res.fileName() + ": " + e);
      continue;
    }
    if (st_.verifySha256 && !f.res.sha256.empty()) {
      std::string err;
      if (!verifyFile(f, &err)) {
        f.failedFlag = true;
        f.finalError = err;
        lg::error(f.res.fileName() + ": " + err);
        continue;
      }
      lg::info(f.res.fileName() + " sha256 校验通过");
      f.shaOk = true;
    }
    lg::info("完成: " + f.outPath + " (" + u::fmtBytes((double)f.size) + ")");
  }
}

bool Engine::verifyFile(FileJob& f, std::string* err) {
  u::Sha256 h;
  if (!h.begin()) {
    *err = "sha256 初始化失败";
    return false;
  }
  HANDLE hp = CreateFileW(u::utf8ToWide(f.outPath).c_str(), GENERIC_READ,
                          FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL, nullptr);
  if (hp == INVALID_HANDLE_VALUE) {
    *err = "校验时无法打开文件";
    return false;
  }
  f.hashing = true;
  std::vector<char> buf(1024 * 1024);
  bool ok = true;
  for (;;) {
    DWORD got = 0;
    if (!ReadFile(hp, buf.data(), (DWORD)buf.size(), &got, nullptr)) {
      *err = "读取文件失败 " + lastWinErr();
      ok = false;
      break;
    }
    if (got == 0) break;
    if (!h.update(buf.data(), got)) {
      *err = "sha256 计算失败";
      ok = false;
      break;
    }
  }
  CloseHandle(hp);
  std::string hex;
  if (ok && !h.finish(hex)) {
    *err = "sha256 计算失败";
    ok = false;
  }
  f.hashing = false;
  if (!ok) return false;
  if (u::lower(hex) != u::lower(f.res.sha256)) {
    *err = "sha256 不匹配: " + hex + " (期望 " + f.res.sha256 + ")";
    return false;
  }
  return true;
}

// ---------------------------------------------------------------- 统计 / 快照

long long Engine::totalSize() const {
  long long v = 0;
  for (auto& j : jobs_) v += j->size;
  return v;
}

long long Engine::totalDone() const {
  long long v = 0;
  for (auto& j : jobs_) v += j->done.load();
  return v;
}

long long Engine::totalChunksDone() const {
  long long v = 0;
  for (auto& j : jobs_) v += j->nDone.load();
  return v;
}

long long Engine::totalChunks() const {
  long long v = 0;
  for (auto& j : jobs_) v += (long long)j->chunks.size();
  return v;
}

double Engine::totalSpeed() const { return globalMeter_.rate(); }

int Engine::activeConnections() const { return connections_.load(); }

bool Engine::hasCanceledFiles() const {
  for (auto& j : jobs_)
    if (j->canceledByUser.load()) return true;
  return false;
}

bool Engine::hasDiscardedFiles() const {
  for (auto& j : jobs_)
    if (j->discarded.load()) return true;
  return false;
}

int Engine::runningFiles() const {
  int n = 0;
  for (auto& j : jobs_)
    if (j->nRunning.load() > 0) ++n;
  return n;
}

SnapFile Engine::snapshot(size_t idx, size_t maxChunks) const {
  SnapFile sf;
  if (idx >= jobs_.size()) return sf;
  const FileJob& f = *jobs_[idx];
  sf.name = f.res.repo.empty() ? f.res.path : (f.res.repo + "/" + f.res.path);
  sf.outPath = f.outPath;
  sf.size = f.size;
  sf.done = f.done.load();
  sf.total = (int)f.chunks.size();
  sf.completed = f.nDone.load();
  sf.running = f.nRunning.load();
  sf.failedCount = f.nFailed.load();
  sf.speed = f.meter.rate();
  sf.complete = f.complete.load();
  sf.skipped = f.skipped;
  sf.failed = f.failedFlag.load();
  sf.hashing = f.hashing.load();
  sf.shaOk = f.shaOk.load();
  sf.canceled = f.canceledByUser.load() || f.cancelRequested.load();
  sf.discarded = f.discarded.load();
  sf.error = f.finalError;
  sf.skipReason = f.skipReason;
  for (auto& s : f.res.sources) {
    if (!sf.sites.empty()) sf.sites += ",";
    sf.sites += s.siteId;
  }
  std::vector<SnapChunk> pending, donec;
  {
    std::lock_guard<std::mutex> lk(f.mu);
    for (size_t i = 0; i < f.chunks.size(); ++i) {
      const Chunk& c = f.chunks[i];
      SnapChunk sc;
      sc.index = (int)i;
      sc.state = c.state;
      sc.done = c.done;
      sc.size = c.size;
      if (c.siteOrd >= 0 && c.siteOrd < (int)f.res.sources.size()) sc.site = f.res.sources[c.siteOrd].siteId;
      sc.err = c.lastError;
      if (c.state == 2)
        donec.push_back(sc);
      else
        pending.push_back(sc);
    }
  }
  size_t lim = maxChunks;
  if (lim == 0 || (pending.empty() && donec.size() <= lim)) {
    for (auto& sc : pending) sf.chunks.push_back(sc);
    for (auto& sc : donec) sf.chunks.push_back(sc);
  } else {
    for (size_t i = 0; i < pending.size() && i < lim; ++i) sf.chunks.push_back(pending[i]);
    size_t rest = lim > pending.size() ? lim - pending.size() : 0;
    for (size_t i = 0; i < donec.size() && i < rest; ++i) sf.chunks.push_back(donec[i]);
  }
  return sf;
}
