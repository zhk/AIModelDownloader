// i18n.h - 界面多语言：内置中文/英文词条（src\i18n.cpp 的表就是唯一来源），
// 可被 exe 同目录的 lang\<代号>.ini 逐条覆盖（安装包会带一份，方便用户改文案/加语言）
#pragma once

#include <string>
#include <vector>

namespace i18n {

std::string detect();                             // 系统界面语言 -> "zh-CN" / "en-US"
std::string normalize(const std::string& code);   // auto/空 -> detect()；未知 -> "zh-CN"
bool builtin(const std::string& code);            // 只有 zh-CN / en-US 是编译进来的
std::vector<std::string> languages();             // zh-CN、en-US + lang\*.ini 里的额外代号
std::string displayName(const std::string& code); // 下拉框里显示的名字（lang.name 或代号本身）

void setLanguage(const std::string& code);  // 生效语言（顺便把 lang\<code>.ini 的覆盖读进来）
const std::string& language();              // 当前生效的语言代号

// 界面用：未知 key 原样返回 key 本身（漏翻一眼就能看出来）
const std::wstring& w(const char* key);
std::wstring format(const char* key, const std::vector<std::wstring>& args);  // 词条里的 {0} {1}
// UTF-8 版本（日志/控制台/导出用）
const std::string& str(const char* key);

// 把某门语言的全部词条导出成 ini 文本（--dump-lang 用它生成 lang\*.ini 模板）
std::string dump(const std::string& code);

}  // namespace i18n
