// download.cpp - 分块下载引擎
#include "download.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <sstream>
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

// 超过这个大小的文件不自动算 sha256（读盘太慢），改由大小判断 / 用户给哈希
const long long kMaxAutoHashBytes = 32ll * 1024 * 1024;
// 下完之后补台账时允许的最大文件（更大的只有站点给了哈希才记）
const long long kMaxLedgerHashBytes = 1024ll * 1024 * 1024;

bool isHexSha(const std::string& s) {
  if (s.size() != 64) return false;
  for (char c : s) {
    bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
    if (!ok) return false;
  }
  return true;
}

// 把一行拆成两个字段（空格/制表符分隔）
bool splitTwoFields(const std::string& line, std::string* a, std::string* b) {
  size_t i = 0;
  while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
  size_t s2 = i;
  while (i < line.size() && line[i] != ' ' && line[i] != '\t') ++i;
  if (i == s2) return false;
  *a = line.substr(s2, i - s2);
  while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
  if (i >= line.size()) return false;
  *b = u::trim(line.substr(i));
  return !b->empty();
}

// 读 sha256 清单（"<sha256>  <文件名或路径>" 一行一条，# 开头是注释）；相对路径按 baseDir 解析
void loadShaList(const std::string& listPath, const std::string& baseDir,
                 std::map<std::string, std::string>& into) {
  std::string txt;
  if (!u::readFileAll(listPath, txt)) return;
  std::istringstream is(txt);
  std::string line;
  while (std::getline(is, line)) {
    line = u::trim(line);
    if (line.empty() || line[0] == '#') continue;
    std::string hash, path;
    if (!splitTwoFields(line, &hash, &path)) continue;
    hash = u::lower(u::trim(hash));
    if (!isHexSha(hash)) continue;
    if (path.size() >= 2 && path[0] == '*' && path[1] == '*') continue;  // git 风格的忽略标记
    if (path.size() >= 2 && path[0] == '*' && path[1] == '.') continue;
    std::string full = (path.size() >= 2 && (path[1] == ':' || path[0] == '\\' || path[0] == '/'))
                           ? path
                           : u::pathJoin(baseDir, path);
    into[u::lower(full)] = hash;
  }
}

// 列目录里的普通文件（递归最多 3 层，数量封顶），用于把本地文件的哈希扫进台账
void listFiles(const std::string& dir, int depth, std::vector<std::pair<std::string, long long>>& out,
               size_t limit) {
  if (depth > 3 || out.size() >= limit) return;
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW(u::utf8ToWide(u::pathJoin(dir, "*")).c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    std::string n = u::wideToUtf8(fd.cFileName);
    if (n == "." || n == "..") continue;
    std::string full = u::pathJoin(dir, n);
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      listFiles(full, depth + 1, out, limit);
    } else if (!(fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM |
                                        FILE_ATTRIBUTE_REPARSE_POINT))) {
      LARGE_INTEGER sz;
      sz.HighPart = (LONG)fd.nFileSizeHigh;
      sz.LowPart = (LONG)fd.nFileSizeLow;
      out.push_back(std::make_pair(full, sz.QuadPart));
      if (out.size() >= limit) break;
    }
  } while (FindNextFileW(h, &fd));
  FindClose(h);
}

// 读一个 .sha256.txt 里第一条有效哈希（拿不到返回空）
std::string firstHashInTxt(const std::string& txt) {
  std::istringstream is(txt);
  std::string line;
  while (std::getline(is, line)) {
    line = u::trim(line);
    if (line.empty() || line[0] == '#') continue;
    std::string hash, rest;
    if (!splitTwoFields(line, &hash, &rest)) {
      hash = u::lower(line);
      if (isHexSha(hash)) return hash;
      continue;
    }
    hash = u::lower(hash);
    if (isHexSha(hash)) return hash;
  }
  return std::string();
}

}  // namespace

std::string Engine::stripHashSpec(const std::string& spec, std::string* sha256) {
  if (sha256) sha256->clear();
  size_t h = spec.rfind('#');
  if (h == std::string::npos || h + 1 >= spec.size()) return spec;
  std::string tail = u::trim(spec.substr(h + 1));
  if (!isHexSha(tail)) return spec;
  if (sha256) *sha256 = tail;
  return u::trim(spec.substr(0, h));
}

Engine::Engine(const Settings& st, const SiteRegistry& reg) : st_(st), reg_(reg) {}

Engine::~Engine() {}

void Engine::cancelAllJobs() {
  cancel_.store(true);
  // jobs_ 会被解析线程追加（vector 可能重分配），读它必须拿锁；调用方此时不持有任何锁
  std::lock_guard<std::mutex> lk(jobsMu_);
  for (auto& j : jobs_) j->cancelRequested.store(true);
  qCv_.notify_all();
}

void Engine::requestCancel() { cancelAllJobs(); }

bool Engine::requestStopFile(size_t idx, bool discard) {
  FileJob* fp = nullptr;
  {
    std::lock_guard<std::mutex> lk(jobsMu_);
    if (idx >= jobs_.size()) return false;
    fp = jobs_[idx].get();
  }
  FileJob& f = *fp;
  if (f.skipped || f.complete.load() || f.discarded.load()) return false;
  // 已经停下的文件（点过“停止”、失败、或 --max-time 到点）也允许“取消”：断点还在就能删掉。
  // 这时 run() 可能早就结束了，finishFiles() 不会再跑，所以能当场删就当场删
  bool stopped = f.cancelRequested.load() || f.canceledByUser.load();
  if (stopped && !discard) return false;  // 再点一次“停止”没意义（按钮此时显示的是“继续”）
  if (discard) f.discardOnCancel = true;  // 延迟删除时（下面 nRunning > 0）要靠 finishFiles() 收尾删
  if (!stopped) {
    f.cancelRequested.store(true);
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
    if (!discard) saveState(f);  // 断点立刻落地：界面上这一行已经变“已停止”，
                                 // 这时 .part/.state 就都在（以前要等 5 秒一次的定时存盘）
    lg::warn(f.res.fileName() + (discard ? " 已请求取消（将删除断点）" : " 已请求停止（保留断点）"));
  }
  if (discard) {
    if (f.nRunning.load() > 0)
      lg::info(f.res.fileName() + " 有分块还没退出，等它们停下来再删断点");
    else
      discardBreakpoint(f);
  }
  return true;
}

// 删断点 + 标记 discarded。只在没有分块写这个文件时调用（finishFiles 里在 worker join 之后）。
void Engine::discardBreakpoint(FileJob& f) {
  if (f.discarded.load()) return;
  f.discardOnCancel = true;
  DeleteFileW(u::utf8ToWide(f.partPath).c_str());
  DeleteFileW(u::utf8ToWide(f.statePath).c_str());
  f.discarded.store(true);
  lg::warn("已取消并删除断点: " + f.res.fileName());
}

// ---------------------------------------------------------------- sha256 台账

std::string Engine::sidecarPathFor(const std::string& outPath) { return outPath + ".sha256.txt"; }

std::string Engine::hashFileAt(const std::string& utf8Path) const {
  HANDLE h = CreateFileW(u::utf8ToWide(utf8Path).c_str(), GENERIC_READ,
                         FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                         FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return std::string();
  u::Sha256 sh;
  if (!sh.begin()) {
    CloseHandle(h);
    return std::string();
  }
  std::vector<char> buf(1024 * 1024);
  bool ok = true;
  for (;;) {
    DWORD got = 0;
    if (!ReadFile(h, buf.data(), (DWORD)buf.size(), &got, nullptr)) {
      ok = false;
      break;
    }
    if (got == 0) break;
    if (!sh.update(buf.data(), got)) {
      ok = false;
      break;
    }
  }
  CloseHandle(h);
  std::string hex;
  if (!ok || !sh.finish(hex)) return std::string();
  return u::lower(hex);
}

void Engine::recordKnownHash(const std::string& path, const std::string& hex) {
  std::string h = u::lower(hex);
  if (!isHexSha(h)) return;
  {
    std::lock_guard<std::mutex> lk(hashMu_);
    knownHash_[u::lower(path)] = h;
  }
  std::string name = u::baseName(path);
  u::writeFileAtomic(sidecarPathFor(path), h + "  " + name + "\n");
  std::string agg = u::pathJoin(u::dirName(path), "sha256.txt");
  std::string txt;
  if (!u::readFileAll(agg, txt)) txt = "# 本目录文件的 sha256 台账（换名下载时可据此认出同样的内容）\n";
  if (u::lower(txt).find(h) == std::string::npos && txt.size() < 512u * 1024u) {
    if (!txt.empty() && txt.back() != '\n') txt += "\n";
    txt += h + "  " + name + "\n";
    u::writeFileAtomic(agg, txt);
  }
}

void Engine::ensureLedger() {
  if (ledgerReady_.exchange(true)) return;
  loadKnownSha256();
}

void Engine::loadKnownSha256() {
  // 只读台账文件，绝不碰 jobs_（addFile() 里调用时已持有 jobsMu_，重复加锁会死锁）：
  // <下载目录>\sha256.txt 是整个目录的台账（相对路径），换名下载时靠它认出同样的内容；
  // 每个文件旁边的 <文件名>.sha256.txt 由 scanLocalHashes() 顺带读掉
  std::map<std::string, std::string> merged;
  loadShaList(u::pathJoin(st_.outDir, "sha256.txt"), st_.outDir, merged);
  if (!merged.empty()) {
    std::lock_guard<std::mutex> lk(hashMu_);
    for (auto& kv : merged) knownHash_[kv.first] = kv.second;
  }
  scanLocalHashes();
}

// 把下载目录里本地文件的哈希补进台账：旁边的 .sha256.txt 是免费的；小文件直接算
void Engine::scanLocalHashes() {
  if (st_.outDir.empty()) return;
  std::vector<std::pair<std::string, long long>> files;
  listFiles(st_.outDir, 0, files, 4000);
  if (files.empty()) return;
  std::map<std::string, std::string> known;
  {
    std::lock_guard<std::mutex> lk(hashMu_);
    known = knownHash_;
  }
  std::map<std::string, std::string> add;
  size_t hashed = 0;
  long long hashedBytes = 0;
  for (auto& fl : files) {
    const std::string& p = fl.first;
    long long sz = fl.second;
    std::string bn = u::lower(u::baseName(p));
    if (u::endsWith(bn, ".part") || u::endsWith(bn, ".state") || u::endsWith(bn, ".tmp") ||
        u::endsWith(bn, ".sha256.txt") || bn == "sha256.txt")
      continue;
    std::string pl = u::lower(p);
    if (known.count(pl)) continue;
    std::string txt, h;
    if (u::readFileAll(sidecarPathFor(p), txt)) h = firstHashInTxt(txt);
    if (h.empty() && sz <= kMaxAutoHashBytes && hashed < 300 && hashedBytes + sz <= 512ll * 1024 * 1024) {
      h = hashFileAt(p);
      if (!h.empty()) {
        ++hashed;
        hashedBytes += sz;
      }
    }
    if (!h.empty()) add[pl] = h;
  }
  if (!add.empty()) {
    std::lock_guard<std::mutex> lk(hashMu_);
    for (auto& kv : add) knownHash_[kv.first] = kv.second;
  }
  lg::info("扫描下载目录台账：" + std::to_string(known.size() + add.size()) + " 条，新算 " +
           std::to_string(hashed) + " 个本地文件（" + u::fmtBytes((double)hashedBytes) + "）");
}

bool Engine::reuseFromLedger(FileJob& f, std::string* note) {
  ensureLedger();
  if (f.res.sha256.empty()) return false;
  std::string want = u::lower(f.res.sha256);
  std::vector<std::string> cand;
  {
    std::lock_guard<std::mutex> lk(hashMu_);
    for (auto& kv : knownHash_) {
      if (kv.second != want || kv.first == u::lower(f.outPath)) continue;
      if (u::fileSize(kv.first) == f.size) cand.push_back(kv.first);  // 台账里的旧路径可能早被删了
    }
  }
  for (auto& c : cand) {
    if (u::fileSize(c) != f.size) continue;
    if (!u::makeDirs(u::dirName(f.outPath))) continue;
    std::wstring wsrc = u::utf8ToWide(c), wdst = u::utf8ToWide(f.outPath);
    bool linked = CreateHardLinkW(wdst.c_str(), wsrc.c_str(), nullptr) != 0;
    if (!linked && !CopyFileW(wsrc.c_str(), wdst.c_str(), FALSE)) continue;
    recordKnownHash(f.outPath, want);
    if (note) *note = (linked ? "已硬链接本地同样的文件 " : "已复制本地同样的文件 ") + c;
    return true;
  }
  if (!cand.empty()) return false;

  // 台账里没有这个哈希：多半是换过名字的大文件（超过 kMaxAutoHashBytes 的不会自动算哈希）。
  // 挑“大小正好相同”的本地文件算一遍，找到就把台账补齐，下次直接命中，不用再重下。
  std::vector<std::pair<std::string, long long>> files;
  listFiles(st_.outDir, 0, files, 4000);
  const std::string self = u::lower(f.outPath);
  int tried = 0;
  long long bytes = 0;
  for (auto& fl : files) {
    if (fl.second != f.size) continue;
    std::string pl = u::lower(fl.first);
    if (pl == self || u::endsWith(pl, ".part") || u::endsWith(pl, ".state") || u::endsWith(pl, ".tmp"))
      continue;
    {
      std::lock_guard<std::mutex> lk(hashMu_);
      if (knownHash_.count(pl)) continue;  // 台账里已经有它的哈希（不匹配才走到这里）
    }
    if (tried >= 16 || bytes + fl.second > 8ll * 1024 * 1024 * 1024) break;  // 最多补算 16 个 / 8 GiB
    std::string h = hashFileAt(fl.first);
    ++tried;
    bytes += fl.second;
    if (h.empty()) continue;
    recordKnownHash(fl.first, h);
    lg::info("补算台账: " + fl.first + " = " + h.substr(0, 16) + "…（" + u::fmtBytes((double)fl.second) + "）");
    if (h == want) {
      if (!u::makeDirs(u::dirName(f.outPath))) return false;
      std::wstring wsrc = u::utf8ToWide(fl.first), wdst = u::utf8ToWide(f.outPath);
      bool linked = CreateHardLinkW(wdst.c_str(), wsrc.c_str(), nullptr) != 0;
      if (!linked && !CopyFileW(wsrc.c_str(), wdst.c_str(), FALSE)) return false;
      recordKnownHash(f.outPath, want);
      if (note) *note = (linked ? "已硬链接本地同样的文件 " : "已复制本地同样的文件 ") + fl.first;
      return true;
    }
  }
  return false;
}

int Engine::checkLocalSha256(FileJob& f, std::string* actual) {
  ensureLedger();
  std::string want = u::lower(f.res.sha256);
  std::string got;
  {
    std::lock_guard<std::mutex> lk(hashMu_);
    auto it = knownHash_.find(u::lower(f.outPath));
    if (it != knownHash_.end()) got = it->second;
  }
  if (got.empty() && !want.empty() && f.size <= kMaxAutoHashBytes) got = hashFileAt(f.outPath);
  if (!got.empty()) {
    recordKnownHash(f.outPath, got);
    *actual = got;
    if (want.empty()) return 0;  // 只知道本地哈希、没有对照值：不能断定它是对是错
    return got == want ? 1 : -1;
  }
  return 0;  // 不知道期望哈希，或文件太大没有台账：交给调用方按大小判断
}

// 复位一个“已停止/失败”的文件（调用方持有 jobsMu_）。断点没了就返回 false：那种情况只能重新添加任务
bool Engine::requeueJobLocked(FileJob& f) {
  if (f.skipped || f.complete.load() || f.discarded.load()) return false;
  bool stopped = f.canceledByUser.load() || f.cancelRequested.load();
  if (!stopped && !f.failedFlag.load()) return false;
  if (f.chunks.empty()) return false;
  if (f.nRunning.load() > 0) return false;  // 还有分块正在中断中，稍等片刻再点继续
  long long partSz = u::fileSize(f.partPath);
  if (partSz != f.size && u::fileSize(f.outPath) != f.size) return false;
  f.cancelRequested.store(false);
  f.canceledByUser.store(false);
  f.discardOnCancel = false;
  f.discarded.store(false);
  f.failedFlag.store(false);
  f.finalError.clear();
  f.shaOk.store(false);
  f.hashing.store(false);
  f.done = 0;
  f.nDone = 0;
  f.nFailed = 0;
  f.nRunning = 0;
  f.meter.reset();
  srcBadResize(f);
  {
    std::lock_guard<std::mutex> fl(f.mu);
    for (auto& c : f.chunks) {
      c.retries = 0;
      c.lastError.clear();
      if (c.state != 2) {
        c.state = 0;
        c.done = 0;
      }
    }
  }
  if (st_.resume && partSz == f.size) loadState(f);
  lg::info("准备继续: " + f.res.fileName() + "（已完成 " + std::to_string(f.nDone.load()) + "/" +
           std::to_string(f.chunks.size()) + " 块）");
  return true;
}

// 会话还在跑时直接把没下完的分块塞回队列（调用方持有 jobsMu_）。
// 若 run() 的监视循环已经收摊（stopWorkers_），这里什么都不做：任务马上就结束，
// 按钮会再亮一次，用户重点一下就走“重新跑 run()”的路径。
void Engine::pushChunksLocked(std::vector<std::pair<int, FileJob*>>& jobs) {
  if (jobs.empty()) return;
  std::lock_guard<std::mutex> qlk(qMu_);
  if (stopWorkers_) return;
  for (auto& pr : jobs) {
    FileJob& f = *pr.second;
    std::lock_guard<std::mutex> fl(f.mu);
    for (size_t ci = 0; ci < f.chunks.size(); ++ci) {
      if (f.chunks[ci].state == 2) continue;
      int src = pickSourceLocked(f, ci);
      if (src < 0) continue;
      Task t;
      t.file = pr.first;
      t.chunk = (int)ci;
      t.srcIdx = src;
      t.attempt = 0;
      q_.push_back(t);
      ++remaining_;
    }
  }
  qCv_.notify_all();
}

// “继续”：把该会话里所有“已停止/失败”的文件重新排队。
// 会话已结束就等调用方再跑一次 run()，还在跑（同会话里别的文件在下）就立即塞回队列。
int Engine::requeueStoppedFiles() {
  const bool live = running_.load() > 0;
  // run() 还在跑但监视循环已经收摊（stopWorkers_ 置位）：这时候排队没人消费，而 requeueJobLocked
  // 又会把“已停止”的标志清掉 —— 那一行既不显示已停止也不会下载，直接卡住。所以拒绝，
  // 让调用方等 run() 结束（界面记下意图，WM_APP_DONE 里自动补上这次继续）
  if (live && !queueAccepting()) return 0;
  std::vector<std::pair<int, FileJob*>> again;  // (jobs_ 下标, 文件)，FileJob 指针稳定
  std::lock_guard<std::mutex> lk(jobsMu_);
  for (size_t fi = 0; fi < jobs_.size(); ++fi)
    if (requeueJobLocked(*jobs_[fi])) again.push_back({(int)fi, jobs_[fi].get()});
  if (live) pushChunksLocked(again);
  return (int)again.size();
}

// 只继续某一个文件（右键菜单用）
bool Engine::requeueStoppedFile(size_t idx) {
  const bool live = running_.load() > 0;
  if (live && !queueAccepting()) return false;  // 同上：收尾中，等 run() 结束后再排
  std::vector<std::pair<int, FileJob*>> again;
  std::lock_guard<std::mutex> lk(jobsMu_);
  if (idx >= jobs_.size()) return false;
  if (!requeueJobLocked(*jobs_[idx])) return false;
  again.push_back({(int)idx, jobs_[idx].get()});
  if (live) pushChunksLocked(again);
  return true;
}

// run() 在跑并且监视循环还没收摊；只有这时往 q_ 里塞分块才有人消费
bool Engine::queueAccepting() const {
  std::lock_guard<std::mutex> lk(qMu_);
  return running_.load() > 0 && !stopWorkers_;
}

// “重新开始”：断点可能已经删了（取消）、也可能还在（停止/失败），一律清空重下。
// 会话还在正常收任务就立即塞回队列；已经停下来则由调用方再跑一次 run()。
bool Engine::restartFile(size_t idx, std::vector<std::string>* notes) {
  const bool live = running_.load() > 0;
  if (live && !queueAccepting()) return false;  // 收尾中，塞进去没人消费
  std::vector<std::pair<int, FileJob*>> again;
  std::string name;
  {
    std::lock_guard<std::mutex> lk(jobsMu_);
    if (idx >= jobs_.size()) return false;
    FileJob& f = *jobs_[idx];
    if (f.nRunning.load() > 0) return false;  // 还有分块在中途中，稍等再点
    bool restartable =
        f.discarded.load() || f.failedFlag.load() || f.canceledByUser.load() || f.cancelRequested.load();
    if (!restartable || f.complete.load() || f.skipped) return false;
    name = f.res.fileName();
    // 从零开始：断点、哈希、进度、站点封禁记录全部清掉。
    // purge 队列时先把 cancelRequested 留着（true），免得同时有分块 worker 正在往回塞重试任务
    f.cancelRequested.store(true);
    DeleteFileW(u::utf8ToWide(f.partPath).c_str());
    DeleteFileW(u::utf8ToWide(f.statePath).c_str());
    {
      std::lock_guard<std::mutex> ql(qMu_);  // 锁顺序与其它函数一致：jobsMu_ → qMu_
      for (auto it = q_.begin(); it != q_.end();) {
        if (it->file == (int)idx) {
          it = q_.erase(it);
          --remaining_;
        } else {
          ++it;
        }
      }
    }
    f.discarded.store(false);
    f.discardOnCancel = false;
    f.failedFlag.store(false);
    f.complete.store(false);
    f.shaOk.store(false);
    f.hashing.store(false);
    f.done = 0;
    f.nDone = 0;
    f.nFailed = 0;
    f.nRunning = 0;
    f.finalError.clear();
    f.meter.reset();
    srcBadResize(f);
    {
      std::lock_guard<std::mutex> fl(f.mu);
      f.chunks.clear();
    }
    planChunks(f, notes);  // 重新分块 + 预分配新的 .part（按当前的 st_.chunkBytes()）
    if (f.chunks.empty() || f.failedFlag.load()) {
      // 连 .part 都建不出来（目录没权限之类）：断点已经删了，标记成“已取消”让右键还能清除/重试
      f.discarded.store(true);
      return false;
    }
    f.cancelRequested.store(false);
    f.canceledByUser.store(false);
    again.push_back({(int)idx, &f});
    if (live) pushChunksLocked(again);
  }
  lg::info("重新开始: " + name + "（已清空断点，从零下载）");
  return true;
}

// “清除”：只把这一行从任务列表里移掉。任务里其它文件的下标要跟着前移，
// 否则队列里排着的分块会按旧下标找错文件（所以连 q_ 一起改）。
bool Engine::removeFile(size_t idx) {
  std::lock_guard<std::mutex> lk(jobsMu_);
  if (idx >= jobs_.size()) return false;
  FileJob& f = *jobs_[idx];
  if (f.nRunning.load() > 0) return false;
  if (!f.discarded.load()) return false;  // 只有用过“取消”（断点已删）的行才能清除
  std::string out = f.outPath;
  {
    // 锁顺序与其它函数一致：jobsMu_ → qMu_
    std::lock_guard<std::mutex> ql(qMu_);
    for (auto it = q_.begin(); it != q_.end();) {
      if (it->file == (int)idx) {
        it = q_.erase(it);
        --remaining_;
      } else {
        if (it->file > (int)idx) --it->file;
        ++it;
      }
    }
    qCv_.notify_all();
  }
  jobs_.erase(jobs_.begin() + (std::ptrdiff_t)idx);
  plannedOut_.erase(u::lower(out));  // 同一会话里再添加同一个文件时还能按默认路径放
  return true;
}

bool Engine::fileDiscarded(size_t idx) const {
  std::lock_guard<std::mutex> lk(jobsMu_);
  if (idx >= jobs_.size()) return false;
  return jobs_[idx]->discarded.load();
}

bool Engine::addFile(Resolved&& res, std::vector<std::string>* notes) {
  std::lock_guard<std::mutex> jobsLk(jobsMu_);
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
      std::string actual;
      int hs = st_.hashSkip ? checkLocalSha256(f, &actual) : 0;
      if (hs >= 0) {  // sha256 已确认一致，或没有可对照的哈希（沿用按大小跳过的老行为）
        f.skipped = true;
        f.skipReason = hs == 1 ? "sha256 一致" : "文件已存在";
        f.complete = true;
        f.done = f.size;
        jobs_.push_back(std::move(up));
        std::string note = "已存在，跳过: " + name;
        if (hs == 1)
          note += "（sha256 " + actual.substr(0, 16) + "… 一致）";
        else
          note += "（大小一致，未校验 sha256）";
        if (notes) notes->push_back(note);
        return true;
      }
      if (notes)
        notes->push_back("本地同名文件 sha256 与期望不符（" + actual.substr(0, 16) + "…），重新下载: " + name);
    } else {
      if (notes) notes->push_back("已存在但大小不符，重新下载: " + name);
      DeleteFileW(u::utf8ToWide(out).c_str());
    }
  }

  // 同样的内容可能已经用别的名字下过：直接硬链接/复制过来，不必再下一遍
  if (st_.hashSkip && !st_.force && st_.skipExisting && !f.res.sha256.empty()) {
    std::string rnote;
    if (reuseFromLedger(f, &rnote)) {
      f.skipped = true;
      f.skipReason = "sha256 相同的本地文件";
      f.complete = true;
      f.done = f.size;
      jobs_.push_back(std::move(up));
      if (notes) notes->push_back("跳过下载，" + rnote + "（" + name + "）");
      return true;
    }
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
  // 解析线程可能正在追加 jobs_ → 先取快照再逐个存盘（存盘本身是 IO，别拿着 jobsMu_ 做）
  std::vector<FileJob*> fps;
  {
    std::lock_guard<std::mutex> lk(jobsMu_);
    fps.reserve(jobs_.size());
    for (auto& j : jobs_) fps.push_back(j.get());
  }
  for (FileJob* j : fps) {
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
  // jobs_ 会被解析线程中途追加（vector 可能重分配）→ 先在 jobsMu_ 下取一份指针快照，
  // 放开 jobsMu_ 之后再拿 qMu_（顺序与 requeueStoppedFiles 一致：jobsMu_ → qMu_，不会反向）
  std::vector<FileJob*> fps;
  {
    std::lock_guard<std::mutex> jl(jobsMu_);
    fps.reserve(jobs_.size());
    for (auto& j : jobs_) fps.push_back(j.get());
  }
  std::lock_guard<std::mutex> lk(qMu_);
  for (size_t fi = 0; fi < fps.size(); ++fi) {
    FileJob& f = *fps[fi];  // fi 就是 jobs_ 下标（jobs_ 只追加，不删除），worker 那边按它取回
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
                                   // （读循环每读完一小块查一次；连接卡住时最多等 receiveTimeoutMs）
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
    FileJob* fp = nullptr;
    {
      // jobs_ 会被解析线程追加（vector 可能重分配）→ 读它要拿锁；FileJob 对象本身指针稳定
      std::lock_guard<std::mutex> lk(jobsMu_);
      if (t.file < 0 || t.file >= (int)jobs_.size()) continue;
      fp = jobs_[(size_t)t.file].get();
    }
    if (!fp) continue;
    FileJob& f = *fp;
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
  // GUI 里"继续"会让同一个引擎再跑一遍：先把上一轮的停止/取消/计数状态清掉
  running_.fetch_add(1);
  struct RunGuard {
    Engine* e;
    ~RunGuard() { e->running_.fetch_sub(1); }
  } guard{this};
  cancel_.store(false);
  {
    std::lock_guard<std::mutex> lk(qMu_);
    q_.clear();
    remaining_ = 0;
    stopWorkers_ = false;
  }
  globalMeter_.reset();
  if (st_.hashSkip) ensureLedger();
  queueAll();
  if (remaining_ <= 0) {
    finishFiles();
    return failedFiles() ? 1 : 0;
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
        saveStateAll();  // 立刻把已完成分块写进 .state：界面上这一行已经变“已停止”，
                         // 崩了/强杀也不丢这段进度（以前要等 worker 收摊，慢站点上是好几秒）
      }
      if (deadline && u::nowMs() >= deadline) {
        lg::warn("已达到 --max-time 时限，停止（分块进度已保存，可续传）");
        cancelAllJobs();
        saveStateAll();  // 同上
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
  return failedFiles() ? 1 : 0;
}

void Engine::finishFiles() {
  // 同样先取 jobs_ 快照：解析线程可能还在往里加文件（收尾时加进来的这次不处理）
  std::vector<FileJob*> fps;
  {
    std::lock_guard<std::mutex> jl(jobsMu_);
    fps.reserve(jobs_.size());
    for (auto& j : jobs_) fps.push_back(j.get());
  }
  for (FileJob* j : fps) {
    FileJob& f = *j;
    if (f.skipped || f.complete) continue;
    if (f.cancelRequested.load()) {
      f.canceledByUser.store(true);
      if (f.discardOnCancel) {
        // 界面线程可能已经当场删过了（那时 run() 可能已经结束），discardBreakpoint 不会重复删/重复记日志
        discardBreakpoint(f);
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
      if (st_.hashSkip) recordKnownHash(f.outPath, f.res.sha256);
    } else if (st_.hashSkip && f.size <= kMaxLedgerHashBytes) {
      // 站点没给哈希（或关掉了校验）：自己算一遍记进台账，下次同样的内容就不用再下
      std::string h = hashFileAt(f.outPath);
      if (!h.empty()) recordKnownHash(f.outPath, h);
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
  std::lock_guard<std::mutex> lk(jobsMu_);
  long long v = 0;
  for (auto& j : jobs_) v += j->size;
  return v;
}

long long Engine::totalDone() const {
  std::lock_guard<std::mutex> lk(jobsMu_);
  long long v = 0;
  for (auto& j : jobs_) v += j->done.load();
  return v;
}

long long Engine::totalChunksDone() const {
  std::lock_guard<std::mutex> lk(jobsMu_);
  long long v = 0;
  for (auto& j : jobs_) v += j->nDone.load();
  return v;
}

long long Engine::totalChunks() const {
  std::lock_guard<std::mutex> lk(jobsMu_);
  long long v = 0;
  for (auto& j : jobs_) v += (long long)j->chunks.size();
  return v;
}

double Engine::totalSpeed() const { return globalMeter_.rate(); }

int Engine::activeConnections() const { return connections_.load(); }

bool Engine::hasCanceledFiles() const {
  std::lock_guard<std::mutex> lk(jobsMu_);
  for (auto& j : jobs_)
    if (j->canceledByUser.load()) return true;
  return false;
}

bool Engine::hasDiscardedFiles() const {
  std::lock_guard<std::mutex> lk(jobsMu_);
  for (auto& j : jobs_)
    if (j->discarded.load()) return true;
  return false;
}

int Engine::stoppedFiles() const {
  std::lock_guard<std::mutex> lk(jobsMu_);
  int n = 0;
  for (auto& j : jobs_) {
    if (j->complete.load() || j->skipped || j->discarded.load()) continue;
    if (j->canceledByUser.load() || j->cancelRequested.load()) ++n;
  }
  return n;
}

int Engine::failedFiles() const {
  std::lock_guard<std::mutex> lk(jobsMu_);
  int n = 0;
  for (auto& j : jobs_)
    if (j->failedFlag.load()) ++n;
  return n;
}

int Engine::discardedFiles() const {
  std::lock_guard<std::mutex> lk(jobsMu_);
  int n = 0;
  for (auto& j : jobs_)
    if (j->discarded.load()) ++n;
  return n;
}

int Engine::runningFiles() const {
  std::lock_guard<std::mutex> lk(jobsMu_);
  int n = 0;
  for (auto& j : jobs_)
    if (j->nRunning.load() > 0) ++n;
  return n;
}

SnapFile Engine::snapshot(size_t idx, size_t maxChunks) const {
  SnapFile sf;
  const FileJob* fp = nullptr;
  {
    std::lock_guard<std::mutex> lk(jobsMu_);
    if (idx >= jobs_.size()) return sf;
    fp = jobs_[idx].get();
  }
  const FileJob& f = *fp;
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
