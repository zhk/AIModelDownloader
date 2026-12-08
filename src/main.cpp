// main.cpp - AI 模型多站点分块下载器
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "config.h"
#include "download.h"
#include "http.h"
#include "log.h"
#include "sites.h"
#include "ui.h"
#include "util.h"

namespace {

std::atomic<bool> g_cancel{false};
std::atomic<int> g_ctrlC{0};

BOOL WINAPI ctrlHandler(DWORD type) {
  (void)type;
  if (g_ctrlC.fetch_add(1) >= 1) {
    printf("\n再次收到 Ctrl+C，强制退出\n");
    ExitProcess(130);
  }
  g_cancel.store(true);
  return TRUE;
}

void usage(const char* argv0) {
  printf(
      "AI 模型多站点分块下载器 (HuggingFace / hf-mirror / 魔搭 ModelScope ...)\n"
      "用法: %s [选项] [模型文件...]\n\n"
      "模型文件写法:\n"
      "  org/仓库/路径/文件.ext         例: Qwen/Qwen2.5-0.5B-Instruct/model.safetensors\n"
      "  org/仓库                       下载整个仓库的模型文件(可用 --include 过滤)\n"
      "  org/仓库/*.safetensors         通配符\n"
      "  https://...                    任意直接 URL\n"
      "  文件名.ext                     按文件名搜索（含常见重打包仓库规则）\n"
      "  仓库名@修订版/文件             例: org/repo@main/config.json\n"
      "  任意写法#sha256                例: org/repo/model.gguf#c038...（64 位十六进制）\n"
      "                                 本地（含改过名的）已有同 sha256 的文件就不再下载：\n"
      "                                 ≤ 32MB 自动哈希比对，更大的靠 <下载目录>\\sha256.txt 台账\n\n"
      "选项:\n"
      "  -o, --out DIR        下载目录 (默认 <exe 所在目录>\\downloads 或 settings.ini 的 out_dir)\n"
      "  -t, --threads N      并发线程数 (默认 8)\n"
      "  -c, --chunk-mb N     分块大小 MB (默认 64)\n"
      "  -s, --sites A,B      站点列表 (默认 hf,hf-mirror,modelscope)\n"
      "  -i, --include GLOBS  目录/通配符下载时的文件过滤，逗号分隔\n"
      "  -r, --repo REPO      指定仓库 (配合 --file)\n"
      "  -f, --file PATH      指定仓库内文件路径\n"
      "      --rev REV        指定修订版 (main/master/commit)\n"
      "      --token T        HF token，或环境变量 HF_TOKEN\n"
      "      --tree           按 仓库/路径 建立子目录\n"
      "      --force          覆盖已存在文件\n"
      "      --no-resume      不使用断点续传\n"
      "      --no-verify      不校验站点提供的 sha256\n"
      "      --sha256 H       指定要比对/校验的 sha256(64 位十六进制)，本地已有同样内容就不再下载\n"
      "                       （只对只解析出一个文件的写法有效；多文件请写成 写法#sha256）\n"
      "      --no-hash-skip   关掉本地 sha256 台账比对（默认开启；--force 会强制重下）\n"
      "      --max-time N     N 秒后自动停止(分块进度保存，可续传)\n"
      "      --list           只列出仓库文件，不下载\n"
      "      --info           只探测文件与各站点情况\n"
      "      --init           写出 settings.ini（当前设置，可被命令行选项覆盖）\n"
      "      --config PATH    使用指定配置文件\n"
      "      --ascii          纯 ASCII 界面\n"
      "      --ui             强制使用图形化(刷新式)界面，即使输出被重定向\n"
      "      --no-ui          不显示刷新式界面，只输出简单进度\n"
      "      --no-color       禁用颜色\n"
      "      --yes            跳过确认\n"
      "      --log PATH       日志文件 (默认 <下载目录>/download.log)\n"
      "  -h, --help           显示帮助\n\n"
      "示例:\n"
      "  %s Qwen/Qwen2.5-0.5B-Instruct/tokenizer.json -o E:\\models -t 12 -c 8\n"
      "  %s Qwen/Qwen2.5-0.5B-Instruct --include \"*.safetensors\"\n"
      "  %s -s hf-mirror,modelscope org/repo/model-00001-of-00002.safetensors\n",
      argv0, argv0, argv0, argv0);
}

std::string repoFromSpec(const std::string& spec) {
  std::string s = u::trim(spec);
  while (!s.empty() && (s.front() == '/' || s.back() == '/')) {
    if (s.front() == '/') s.erase(s.begin());
    if (!s.empty() && s.back() == '/') s.pop_back();
  }
  auto seg = u::split(s, '/', true);
  if (seg.size() < 2) return s;
  return seg[0] + "/" + seg[1];
}

}  // namespace

int main(int argc, char** argv) {
  u::enableUtf8Console();
  bool ansi = u::consoleTryEnableAnsi();

  SetConsoleCtrlHandler(ctrlHandler, TRUE);

  Config cfg;
  std::string configPath;
  std::vector<std::string> specs;
  std::string repoOverride, fileOverride, revOverride, includeOverride, tokenOverride, outOverride, sitesOverride,
      logPath;
  int threadsOverride = 0, chunkOverride = 0, maxTimeOverride = 0;
  std::string shaOverride;
  bool noHashSkip = false;
  bool forceOverride = false, noResume = false, noVerify = false, treeOverride = false, ascii = false,
       noColor = false, yes = false, listOnly = false, infoOnly = false, initCfg = false, forceUi = false,
       noUi = false;

  for (int i = 1; i < argc; ++i) {
    std::string a = argv[i];
    auto next = [&](const char* what) -> std::string {
      if (i + 1 >= argc) {
        printf("选项 %s 缺少参数(%s)\n", a.c_str(), what);
        exit(2);
      }
      return argv[++i];
    };
    if (a == "-h" || a == "--help") {
      usage(argv[0]);
      return 0;
    } else if (a == "--config") {
      configPath = next("路径");
    } else if (a == "-o" || a == "--out") {
      outOverride = next("目录");
    } else if (a == "-t" || a == "--threads") {
      threadsOverride = atoi(next("N").c_str());
    } else if (a == "-c" || a == "--chunk-mb") {
      chunkOverride = atoi(next("N").c_str());
    } else if (a == "-s" || a == "--sites") {
      sitesOverride = next("站点列表");
    } else if (a == "-i" || a == "--include") {
      includeOverride = next("通配符");
    } else if (a == "-r" || a == "--repo") {
      repoOverride = next("仓库");
    } else if (a == "-f" || a == "--file") {
      fileOverride = next("文件路径");
    } else if (a == "--rev") {
      revOverride = next("修订版");
    } else if (a == "--token") {
      tokenOverride = next("token");
    } else if (a == "--log") {
      logPath = next("路径");
    } else if (a == "--max-time") {
      maxTimeOverride = atoi(next("秒").c_str());
    } else if (a == "--tree") {
      treeOverride = true;
    } else if (a == "--force") {
      forceOverride = true;
    } else if (a == "--no-resume") {
      noResume = true;
    } else if (a == "--no-verify") {
      noVerify = true;
    } else if (a == "--sha256") {
      shaOverride = next("sha256");
    } else if (a == "--no-hash-skip") {
      noHashSkip = true;
    } else if (a == "--ascii") {
      ascii = true;
    } else if (a == "--ui") {
      forceUi = true;
    } else if (a == "--no-ui") {
      noUi = true;
    } else if (a == "--no-color") {
      noColor = true;
    } else if (a == "--yes" || a == "-y") {
      yes = true;
    } else if (a == "--list") {
      listOnly = true;
    } else if (a == "--info") {
      infoOnly = true;
    } else if (a == "--init") {
      initCfg = true;
    } else if (!a.empty() && a[0] == '-' && a.size() > 1) {
      printf("未知选项: %s  (用 --help 查看用法)\n", a.c_str());
      return 2;
    } else {
      specs.push_back(a);
    }
  }

  if (configPath.empty()) {
    std::string d = Config::defaultPath();
    if (u::fileExists(d))
      configPath = d;
    else if (u::fileExists("settings.ini"))
      configPath = "settings.ini";
  }
  if (!configPath.empty()) {
    if (!cfg.load(configPath)) cfg.errors.push_back("无法读取配置: " + configPath);
  }
  Settings& st = cfg.s;
  if (st.token.empty()) {
    wchar_t buf[4096];
    DWORD n = GetEnvironmentVariableW(L"HF_TOKEN", buf, (DWORD)(sizeof(buf) / sizeof(wchar_t)));
    if (n > 0 && n < (DWORD)(sizeof(buf) / sizeof(wchar_t))) st.token = u::wideToUtf8(std::wstring(buf, n));
  }
  if (!outOverride.empty()) st.outDir = outOverride;
  if (threadsOverride > 0) st.threads = threadsOverride;
  if (chunkOverride > 0) st.chunkMB = chunkOverride;
  if (!sitesOverride.empty()) st.sitesCsv = sitesOverride;
  if (!includeOverride.empty()) st.includeGlob = includeOverride;
  if (!tokenOverride.empty()) st.token = tokenOverride;
  if (treeOverride) st.treeLayout = true;
  if (forceOverride) st.force = true;
  if (noResume) st.resume = false;
  if (noVerify) st.verifySha256 = false;
  if (noHashSkip) st.hashSkip = false;
  if (!shaOverride.empty()) {
    std::string chk;
    if (Engine::stripHashSpec("x#" + shaOverride, &chk).size() != 1 || chk.empty()) {
      printf("--sha256 需要 64 位十六进制哈希（收到: %s）\n", shaOverride.c_str());
      return 2;
    }
    shaOverride = u::lower(chk);
  }
  if (maxTimeOverride > 0) st.maxTimeSec = maxTimeOverride;
  if (ascii) st.asciiUi = true;
  if (noColor) st.uiColor = false;
  if (st.threads < 1) st.threads = 1;
  if (st.threads > 64) st.threads = 64;
  if (st.chunkMB < 1) st.chunkMB = 1;
  if (st.maxChunkLines < 0) st.maxChunkLines = 0;

  if (st.outDir.empty()) st.outDir = defaultDownloadDir();
  if (!u::pathIsAbsolute(st.outDir)) st.outDir = u::makeAbsolute(st.outDir);
  if (initCfg) {
    std::string p = configPath.empty() ? "settings.ini" : configPath;
    cfg.path = p;
    if (cfg.saveTo(p))
      printf("已写出配置文件: %s\n", p.c_str());
    else
      printf("写出配置失败: %s\n", p.c_str());
    return 0;
  }

  if (!fileOverride.empty()) {
    if (repoOverride.empty())
      specs.push_back(fileOverride);  // 只有文件名：走搜索
    else
      specs.push_back(repoOverride + "/" + fileOverride);
  } else if (!repoOverride.empty()) {
    specs.push_back(repoOverride);
  }

  bool interactiveMode = false;
  if (specs.empty()) {
    interactiveMode = true;
    if (!ui::interactive(specs, st, configPath.empty() ? "(未使用配置文件)" : configPath)) {
      printf("已取消\n");
      return 0;
    }
  }
  if (specs.empty()) {
    printf("没有输入模型名，退出\n");
    return 2;
  }

  http::Config hc;
  hc.verifyTls = st.verifyTls;
  hc.systemProxy = st.systemProxy;
  hc.proxy = st.proxy;
  hc.proxyBypass = st.proxyBypass;
  hc.connectTimeoutMs = st.connectTimeoutSec * 1000;
  hc.receiveTimeoutMs = st.readTimeoutSec * 1000;
  if (!st.userAgent.empty()) hc.userAgent = st.userAgent;
  if (!http::init(hc)) {
    printf("初始化 HTTP 失败 (WinHTTP)\n");
    return 1;
  }

  SiteRegistry reg;
  reg.configure(st);
  printf("站点:");
  for (auto* s : reg.active()) printf(" %s", s->label.c_str());
  printf("\n");
  if (!cfg.errors.empty()) {
    for (auto& e : cfg.errors) printf("配置提示: %s\n", e.c_str());
  }

  u::makeDirs(st.outDir);
  if (logPath.empty())
    logPath = u::pathJoin(st.outDir, "download.log");
  lg::setLogFile(logPath);
  lg::info("开始: " + std::to_string(specs.size()) + " 个输入, 目录 " + st.outDir);

  Resolver resolver(reg, st);
  resolver.revOverride = revOverride;
  Engine engine(st, reg);

  bool listMode = listOnly;
  int failures = 0;
  for (auto& specRaw : specs) {
    // 写法后面可以跟 "#sha256"（64 位十六进制）：先比对本地文件的哈希，同样的内容不再下载
    std::string userSha, spec = Engine::stripHashSpec(specRaw, &userSha);
    if (!userSha.empty())
      printf("  · 按你给的 sha256 比对: %s…\n", u::lower(userSha).substr(0, 16).c_str());
    if (listMode) {
      std::string repo = repoFromSpec(spec);
      printf("\n仓库 %s 的文件:\n", repo.c_str());
      bool any = false;
      for (auto* s : reg.active()) {
        if (s->treeTpl.empty()) continue;
        std::string err;
        auto files = listSiteFiles(*s, repo, revOverride, st.token, &g_cancel, &err);
        if (files.empty()) {
          printf("  %s: %s\n", s->label.c_str(), err.empty() ? "无结果" : err.c_str());
          continue;
        }
        any = true;
        std::vector<std::string> globs = u::splitComma(includeOverride.empty() ? st.includeGlob : includeOverride);
        printf("  %s: %zu 个文件\n", s->label.c_str(), files.size());
        for (auto& f : files) {
          if (!globs.empty()) {
            bool keep = false;
            for (auto& g : globs)
              if (u::wildcardMatch(g, f.path)) keep = true;
            if (!keep) continue;
          }
          printf("    %-52s %10s  %s\n", f.path.c_str(), u::fmtBytes((double)f.size).c_str(),
                 f.sha256.empty() ? "" : f.sha256.substr(0, 16).c_str());
        }
        break;
      }
      if (!any) ++failures;
      continue;
    }

    std::vector<std::string> notes;
    auto resolved = resolver.resolve(spec, &g_cancel, &notes);
    for (auto& n : notes) printf("  · %s\n", n.c_str());
    if (resolved.empty()) {
      printf("未解析到文件: %s\n", spec.c_str());
      ++failures;
      continue;
    }
    // --sha256 是给“这一个写法只解析出一个文件”用的；多文件写法请在每个写法后面自己写 #sha256
    if (userSha.empty() && !shaOverride.empty()) {
      if (resolved.size() == 1) {
        userSha = shaOverride;
        printf("  · 按 --sha256 比对: %s…\n", userSha.substr(0, 16).c_str());
      } else
        printf("  · --sha256 对“%s”不起作用：它解析出 %zu 个文件，请写成 写法#sha256\n", specRaw.c_str(),
               resolved.size());
    }
    for (auto& r : resolved) {
      if (!userSha.empty()) {
        if (!r.sha256.empty() && u::lower(r.sha256) != u::lower(userSha))
          printf("  · 注意：站点给的 sha256 与你写的不同，按你写的校验\n");
        r.sha256 = userSha;
      }
      if (infoOnly) {
        printf("\n%s (%s)\n", r.path.c_str(), u::fmtBytes((double)r.size).c_str());
        if (!r.error.empty()) printf("  错误: %s\n", r.error.c_str());
        if (!r.sha256.empty()) printf("  sha256: %s\n", r.sha256.c_str());
        for (auto& s : r.sources)
          printf("  [%s] %s %s\n", s.siteId.c_str(),
                 s.ranges ? "支持分块" : "不支持分块", u::fmtBytes((double)s.size).c_str());
        continue;
      }
      if (!r.ok()) {
        printf("无法下载 %s: %s\n", spec.c_str(), r.error.c_str());
        ++failures;
        continue;
      }
      std::vector<std::string> an;
      engine.addFile(std::move(r), &an);
      for (auto& n : an) printf("  · %s\n", n.c_str());
    }
  }

  if (listMode || infoOnly) {
    http::shutdown();
    return failures ? 1 : 0;
  }

  if (engine.fileCount() == 0) {
    printf("没有可下载的文件\n");
    http::shutdown();
    return failures ? 1 : 0;
  }

  // 计划表
  printf("\n下载计划 (%zu 个文件):\n", engine.fileCount());
  long long planBytes = 0;
  for (size_t i = 0; i < engine.fileCount(); ++i) {
    SnapFile sf = engine.snapshot(i, 0);
    planBytes += sf.size;
    printf("  %2zu. %s\n      %s  分块 %d x %s  站点 %s\n      -> %s\n", i + 1, sf.name.c_str(),
           u::fmtBytes((double)sf.size).c_str(), sf.total, u::fmtBytes((double)sf.size / (sf.total ? sf.total : 1)).c_str(),
           sf.sites.c_str(), sf.outPath.c_str());
  }
  printf("总计 %s , 线程 %d , 分块 %dMB\n", u::fmtBytes((double)planBytes).c_str(), st.threads, st.chunkMB);

  bool tty = GetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), nullptr) != 0;
  if (!yes && tty) {
    if (!ui::askYesNo("开始下载?", true)) {
      printf("已取消\n");
      http::shutdown();
      return 0;
    }
  }
  printf("\n");

  std::thread uiThr;
  bool showUi = (tty || forceUi) && !noUi && !g_cancel.load();
  if (showUi)
    uiThr = std::thread([&] { ui::progressLoop(engine, st, g_cancel, ansi || forceUi); });
  else
    printf("下载中…（无界面模式）\n");

  int rc = engine.run(&g_cancel);

  g_cancel.store(true);
  if (uiThr.joinable()) uiThr.join();

  ui::printSummary(engine, st);
  if (lg::errorCount() > 0) printf("有 %zu 条错误，详见 %s\n", lg::errorCount(), logPath.c_str());
  if (rc == 130) printf("已停止。再次运行同样命令即可从断点续传。\n");

  lg::info("结束，退出码 " + std::to_string(rc));
  http::shutdown();
  if (failures && rc == 0) rc = 1;
  return rc;
}
