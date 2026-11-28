#include "common.h"
#include <cstdio>
#include <cstdarg>
#include <deque>

static FILE*                   s_file = nullptr;
static std::mutex              s_mtx;
static std::deque<std::string> s_lines;          // tela do console (limpa com "limpar")
static const size_t            kMaxLines = 500;
// Historico numerado para os testes (a ponte pega o que um comando escreveu).
static std::deque<std::pair<uint64_t, std::string>> s_hist;
static uint64_t                s_seq = 0;
static const size_t            kMaxHist = 2000;
static LogHook                 s_hook = nullptr;

void LogInit(const std::wstring& dir)
{
    std::wstring path = dir + (g_copia > 1 ? L"\\sdcoop_" + std::to_wstring(g_copia) + L".log" : std::wstring(L"\\sdcoop.log"));
    // Binario + bytes UTF-8 (modo "ccs=UTF-8" nao aceita fputs de char e derruba o jogo).
    // _SH_DENYWR: outros programas podem LER o log com o jogo aberto.
    s_file = _wfsopen(path.c_str(), L"wb", _SH_DENYWR);
}

void Log(const char* fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    SYSTEMTIME st;
    GetLocalTime(&st);
    char line[1100];
    snprintf(line, sizeof(line), "[%02d:%02d:%02d] %s", st.wHour, st.wMinute, st.wSecond, buf);

    LogHook hook;
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        if (s_file) { fputs(line, s_file); fputs("\r\n", s_file); fflush(s_file); }
        s_lines.emplace_back(line);
        while (s_lines.size() > kMaxLines) s_lines.pop_front();
        s_hist.emplace_back(++s_seq, buf);
        while (s_hist.size() > kMaxHist) s_hist.pop_front();
        hook = s_hook;
    }
    if (hook) hook(buf);   // fora do lock: a ponte guarda como evento
}

std::vector<std::string> LogSnapshot()
{
    std::lock_guard<std::mutex> lk(s_mtx);
    return std::vector<std::string>(s_lines.begin(), s_lines.end());
}

void LogClearScreen()
{
    std::lock_guard<std::mutex> lk(s_mtx);
    s_lines.clear();
}

uint64_t LogSeq()
{
    std::lock_guard<std::mutex> lk(s_mtx);
    return s_seq;
}

std::string LogDesde(uint64_t seq)
{
    std::lock_guard<std::mutex> lk(s_mtx);
    std::string out;
    for (const auto& h : s_hist) {
        if (h.first <= seq) continue;
        if (!out.empty()) out += '\n';
        out += h.second;
    }
    return out;
}

void LogSetHook(LogHook hook)
{
    std::lock_guard<std::mutex> lk(s_mtx);
    s_hook = hook;
}
