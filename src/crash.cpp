// Registrador de crash. Ver crash.h.
// - VEH (primeiro da fila): guarda num anel as ultimas excecoes graves (codigo, onde, thread, hora). So memoria,
//   sem disco: excecoes de primeira chance pegas por __try (do mod ou do jogo) tambem passam aqui.
// - Filtro de excecao nao tratada: escreve o relatorio e o minidump, depois chama o filtro do jogo (se houver).
//   O jogo pode trocar o filtro depois; o SetUnhandledExceptionFilter dele e trocado na IAT para o nosso continuar
//   na frente.
// - O jogo fechando sozinho logo depois de um erro (ExitProcess/TerminateProcess com codigo de erro, ou com uma
//   excecao grave nos ultimos 5 s): anota quem chamou.
// - Saida pelo DLL_PROCESS_DETACH com excecao grave recente: anota (saida normal nao deixa arquivo).
// - Para o jogador: uma janela diz onde caiu, se foi no mod ou no jogo, e onde estao os arquivos para mandar
//   (aviso_crash=1 no sdcoop.ini; desligado nas copias de teste, para nao travar a rodada).
#include "common.h"
#include "crash.h"
#include "teste.h"
#include <cstdio>
#include <atomic>
#include <intrin.h>
#include <dbghelp.h>   // so os tipos (a dll e carregada na hora)

extern bool TrocarImportPublico(const char* dll, const char* func, void* novo, void** antigo);

namespace crash {

namespace {

struct Exc {
    DWORD     codigo;
    DWORD     thread;
    ULONGLONG tick;
    void*     rip;
    ULONG_PTR info[2];
};
constexpr int kAnel = 16;
Exc                   s_anel[kAnel];
std::atomic<uint32_t> s_n{0};

using SetFiltro_t = LPTOP_LEVEL_EXCEPTION_FILTER(WINAPI*)(LPTOP_LEVEL_EXCEPTION_FILTER);
SetFiltro_t                  s_realSetFiltro = nullptr;
LPTOP_LEVEL_EXCEPTION_FILTER s_filtroJogo = nullptr;
std::atomic<bool>            s_escrevendo{false};
using ExitProcess_t = void(WINAPI*)(UINT);
using TerminateProcess_t = BOOL(WINAPI*)(HANDLE, UINT);
ExitProcess_t      s_realExit = nullptr;
TerminateProcess_t s_realTerminate = nullptr;

bool Grave(DWORD c)
{
    switch (c) {
    case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_ILLEGAL_INSTRUCTION: case EXCEPTION_STACK_OVERFLOW:
    case EXCEPTION_INT_DIVIDE_BY_ZERO: case EXCEPTION_PRIV_INSTRUCTION: case EXCEPTION_IN_PAGE_ERROR:
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: case EXCEPTION_DATATYPE_MISALIGNMENT: case 0xC0000409:
    case 0xE06D7363:   // excecao C++ (throw)
        return true;
    }
    return false;
}

LONG CALLBACK Veh(EXCEPTION_POINTERS* ep)
{
    const DWORD c = ep->ExceptionRecord->ExceptionCode;
    if (Grave(c)) {
        Exc& e = s_anel[s_n.fetch_add(1) % kAnel];
        e.codigo = c;
        e.thread = GetCurrentThreadId();
        e.tick = GetTickCount64();
        e.rip = ep->ExceptionRecord->ExceptionAddress;
        e.info[0] = ep->ExceptionRecord->NumberParameters > 0 ? ep->ExceptionRecord->ExceptionInformation[0] : 0;
        e.info[1] = ep->ExceptionRecord->NumberParameters > 1 ? ep->ExceptionRecord->ExceptionInformation[1] : 0;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void Caminho(wchar_t* out, size_t n, const wchar_t* ext)
{
    if (g_copia > 1) _snwprintf_s(out, n, _TRUNCATE, L"%s\\sdcoop_crash_%d.%s", g_modDir.c_str(), g_copia, ext);
    else             _snwprintf_s(out, n, _TRUNCATE, L"%s\\sdcoop_crash.%s", g_modDir.c_str(), ext);
}

// "sdhdship.exe+0x534680" (sem alocar).
void Onde(const void* a, char* out, size_t n)
{
    HMODULE m = nullptr;
    if (a && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                static_cast<LPCWSTR>(a), &m) && m) {
        char nome[MAX_PATH];
        DWORD k = GetModuleFileNameA(m, nome, MAX_PATH);
        const char* b = nome;
        for (DWORD i = 0; i < k; ++i) if (nome[i] == '\\' || nome[i] == '/') b = nome + i + 1;
        _snprintf_s(out, n, _TRUNCATE, "%s+0x%llX", b,
                    static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(a) - reinterpret_cast<uintptr_t>(m)));
    } else {
        _snprintf_s(out, n, _TRUNCATE, "%p (sem modulo)", a);
    }
}

void Escrever(HANDLE f, const char* fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int k = _vsnprintf_s(buf, sizeof(buf), _TRUNCATE, fmt, ap);
    va_end(ap);
    if (k < 0) k = static_cast<int>(strlen(buf));
    DWORD w;
    WriteFile(f, buf, static_cast<DWORD>(k), &w, nullptr);
}

HANDLE Abrir(bool acrescentar)
{
    wchar_t p[MAX_PATH];
    Caminho(p, MAX_PATH, L"txt");
    HANDLE f = CreateFileW(p, acrescentar ? FILE_APPEND_DATA : GENERIC_WRITE, FILE_SHARE_READ, nullptr,
                           acrescentar ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    return f;
}

void Cabecalho(HANDLE f, const char* oque)
{
    SYSTEMTIME st;
    GetLocalTime(&st);
    Escrever(f, "[%02d:%02d:%02d] sdcoop %s (copia %d): %s\r\n", st.wHour, st.wMinute, st.wSecond, SDCOOP_VERSION,
             g_copia, oque);
}

void Anel(HANDLE f, ULONGLONG desde)
{
    const uint32_t n = s_n.load();
    const uint32_t ini = n > kAnel ? n - kAnel : 0;
    const ULONGLONG agora = GetTickCount64();
    int mostradas = 0;
    for (uint32_t i = ini; i < n; ++i) {
        const Exc& e = s_anel[i % kAnel];
        if (e.tick < desde) continue;
        char onde[300];
        Onde(e.rip, onde, sizeof(onde));
        Escrever(f, "  ha %6llu ms  codigo %08X  thread %5lu  em %s  info %llX %llX\r\n", agora - e.tick, e.codigo,
                 e.thread, onde, static_cast<unsigned long long>(e.info[0]), static_cast<unsigned long long>(e.info[1]));
        ++mostradas;
    }
    if (!mostradas) Escrever(f, "  (nenhuma)\r\n");
}

void Pilha(HANDLE f, const CONTEXT* ctx0)
{
    CONTEXT ctx = *ctx0;
    char onde[300];
    int quadros = 0;
    __try {
        for (; quadros < 32 && ctx.Rip; ++quadros) {
            Onde(reinterpret_cast<void*>(ctx.Rip), onde, sizeof(onde));
            Escrever(f, "  #%02d %s\r\n", quadros, onde);
            DWORD64 base = 0;
            PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(ctx.Rip, &base, nullptr);
            if (!rf) {   // funcao folha: o endereco de volta esta no topo da pilha
                ctx.Rip = *reinterpret_cast<DWORD64*>(ctx.Rsp);
                ctx.Rsp += 8;
                continue;
            }
            void* dados = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ctx.Rip, rf, &ctx, &dados, &frame, nullptr);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        Escrever(f, "  (pilha interrompida)\r\n");
    }
    // Plano B: enderecos no exe ou no mod que estao na pilha (pega quadros que o desenrolar perdeu).
    Escrever(f, "Enderecos de codigo na pilha (bruto):\r\n");
    const auto exe = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto mod = reinterpret_cast<uintptr_t>(g_self);
    int achados = 0;
    __try {
        auto sp = reinterpret_cast<const uintptr_t*>(ctx0->Rsp);
        // Ate o topo da pilha desta thread (o filtro roda na thread que caiu).
        const auto topo = reinterpret_cast<const uintptr_t*>(reinterpret_cast<NT_TIB*>(NtCurrentTeb())->StackBase);
        const int max = topo > sp ? static_cast<int>(topo - sp < 1024 ? topo - sp : 1024) : 0;
        for (int i = 0; i < max && achados < 24; ++i) {
            uintptr_t v = sp[i];
            if ((v > exe && v < exe + 0x3000000) || (mod && v > mod && v < mod + 0x400000)) {
                Onde(reinterpret_cast<void*>(v), onde, sizeof(onde));
                Escrever(f, "  rsp+%04X %s\r\n", i * 8, onde);
                ++achados;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

void Minidump(EXCEPTION_POINTERS* ep)
{
    using Dump_t = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                 PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
    HMODULE dh = LoadLibraryW(L"dbghelp.dll");
    auto fn = dh ? reinterpret_cast<Dump_t>(GetProcAddress(dh, "MiniDumpWriteDump")) : nullptr;
    if (!fn) return;
    wchar_t p[MAX_PATH];
    Caminho(p, MAX_PATH, L"dmp");
    HANDLE f = CreateFileW(p, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    // Tipo do dbghelp.h: ele e empacotado em 4 bytes (uma struct nossa ficaria com o ponteiro no lugar errado).
    MINIDUMP_EXCEPTION_INFORMATION info{};
    info.ThreadId = GetCurrentThreadId();
    info.ExceptionPointers = ep;
    info.ClientPointers = FALSE;
    // MiniDumpWithIndirectlyReferencedMemory (0x40) | MiniDumpWithDataSegs (0x1): poucos MB e da para ler as globais.
    fn(GetCurrentProcess(), GetCurrentProcessId(), f,
       static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithDataSegs), &info, nullptr, nullptr);
    CloseHandle(f);
}

const wchar_t* NomeCodigo(DWORD c)
{
    switch (c) {
    case EXCEPTION_ACCESS_VIOLATION:    return L"acesso inválido à memória";
    case EXCEPTION_STACK_OVERFLOW:      return L"estouro de pilha";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return L"instrução inválida";
    case EXCEPTION_INT_DIVIDE_BY_ZERO:  return L"divisão por zero";
    case EXCEPTION_IN_PAGE_ERROR:       return L"erro lendo do disco";
    case 0xC0000409:                    return L"verificação de segurança falhou";
    case 0xE06D7363:                    return L"exceção C++ não tratada";
    case 0:                             return L"o jogo se fechou sozinho";
    }
    return L"erro desconhecido";
}

bool NoMod(const void* a)
{
    HMODULE m = nullptr;
    return a && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   static_cast<LPCWSTR>(a), &m) && m == g_self;
}

BOOL CALLBACK Minimizar(HWND h, LPARAM)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    // Async: a thread dona da janela pode estar parada (ou ser a que caiu).
    if (pid == GetCurrentProcessId() && IsWindowVisible(h)) ShowWindowAsync(h, SW_MINIMIZE);
    return TRUE;
}

// Janela para o jogador. codigo 0 = fechou sozinho (sem excecao).
void Aviso(DWORD codigo, const void* onde, const EXCEPTION_RECORD* r)
{
    if (!g_cfg.avisoCrash || g_cfg.ponte) return;
    EnumWindows(&Minimizar, 0);        // tira o jogo (tela cheia) da frente
    ClipCursor(nullptr);
    for (int i = 0; i < 8 && ShowCursor(TRUE) < 0; ++i) {}
    char ondeA[300];
    Onde(onde, ondeA, sizeof(ondeA));
    wchar_t ondeW[300];
    MultiByteToWideChar(CP_UTF8, 0, ondeA, -1, ondeW, 300);
    wchar_t det[200] = L"";
    if (r && r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        _snwprintf_s(det, 200, _TRUNCATE, L" (%s no endereço 0x%llX)",
                     r->ExceptionInformation[0] == 0 ? L"leitura" : r->ExceptionInformation[0] == 1 ? L"escrita" : L"execução",
                     static_cast<unsigned long long>(r->ExceptionInformation[1]));
    wchar_t txt[MAX_PATH], dmp[MAX_PATH];
    Caminho(txt, MAX_PATH, L"txt");
    Caminho(dmp, MAX_PATH, L"dmp");
    const bool temDump = GetFileAttributesW(dmp) != INVALID_FILE_ATTRIBUTES;
    SYSTEMTIME st;
    GetLocalTime(&st);
    char sufixo[8] = "";
    if (g_copia > 1) _snprintf_s(sufixo, sizeof(sufixo), _TRUNCATE, "_%d", g_copia);
    wchar_t msg[2048];
    _snwprintf_s(msg, 2048, _TRUNCATE,
        L"O Sleeping Dogs fechou por causa de um erro.\n\n"
        L"O que houve: %s%s\n"
        L"Código: %08X\n"
        L"Onde: %s\n"
        L"%s\n\n"
        L"Hora: %02d:%02d:%02d   Mod coop: %hs\n\n"
        L"O relatório foi salvo em:\n%s\n%s\n\n"
        L"Mande %s para quem faz o mod, junto com o sdcoop%hs.log da mesma pasta.\n\n"
        L"Abrir a pasta agora?",
        NomeCodigo(codigo), det, codigo, ondeW,
        codigo == 0 ? L"(sem exceção: o jogo pediu para fechar logo depois de um erro)"
                    : NoMod(onde) ? L"O erro foi dentro do mod de coop (dinput8.dll)."
                                  : L"O erro foi dentro do jogo (pode ou não ter sido causado pelo mod).",
        st.wHour, st.wMinute, st.wSecond, SDCOOP_VERSION,
        txt, temDump ? dmp : L"(sem minidump)",
        temDump ? L"esses dois arquivos" : L"esse arquivo", sufixo);
    int resp = MessageBoxW(nullptr, msg, L"Sleeping Dogs Coop: o jogo caiu",
                           MB_YESNO | MB_ICONERROR | MB_TOPMOST | MB_SETFOREGROUND | MB_SYSTEMMODAL);
    if (resp == IDYES) {
        wchar_t cmd[MAX_PATH + 40];
        _snwprintf_s(cmd, MAX_PATH + 40, _TRUNCATE, L"explorer.exe /select,\"%s\"", txt);
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
}

// Excecao grave recente que nao seja do proprio mod lendo memoria com __try, nem throw de C++.
const Exc* GraveRecente(ULONGLONG janelaMs)
{
    const uint32_t n = s_n.load();
    const uint32_t fim = n > kAnel ? n - kAnel : 0;
    const ULONGLONG agora = GetTickCount64();
    for (uint32_t i = n; i > fim; --i) {
        const Exc& e = s_anel[(i - 1) % kAnel];
        if (agora - e.tick > janelaMs) break;
        if (e.codigo != 0xE06D7363 && !NoMod(e.rip)) return &e;
    }
    return nullptr;
}

// O jogo pedindo para fechar: se foi com codigo de erro ou logo depois de uma excecao grave, registra e avisa.
void SaidaEstranha(UINT codigoSaida, void* chamador)
{
    const Exc* e = GraveRecente(5000);
    if (codigoSaida == 0 && !e) return;
    if (s_escrevendo.exchange(true)) return;
    HANDLE f = Abrir(false);
    if (f != INVALID_HANDLE_VALUE) {
        char onde[300];
        Onde(chamador, onde, sizeof(onde));
        Cabecalho(f, "o jogo pediu para fechar");
        Escrever(f, "Codigo de saida %u (0x%X), chamado de %s\r\n", codigoSaida, codigoSaida, onde);
        Escrever(f, "Ultimas excecoes graves (VEH):\r\n");
        Anel(f, 0);
        CloseHandle(f);
    }
    Aviso(e ? e->codigo : 0, e ? e->rip : chamador, nullptr);
}

void WINAPI Hook_Exit(UINT c)
{
    SaidaEstranha(c, _ReturnAddress());
    s_realExit(c);
}

BOOL WINAPI Hook_Terminate(HANDLE p, UINT c)
{
    if (p == GetCurrentProcess() || GetProcessId(p) == GetCurrentProcessId())
        SaidaEstranha(c, _ReturnAddress());
    return s_realTerminate(p, c);
}

LONG WINAPI Filtro(EXCEPTION_POINTERS* ep)
{
    if (teste::Quebrado(teste::Q_CRASH)) s_escrevendo = true;   // mutante: nao grava nada
    if (!s_escrevendo.exchange(true)) {
        HANDLE f = Abrir(false);
        if (f != INVALID_HANDLE_VALUE) {
            const EXCEPTION_RECORD* r = ep->ExceptionRecord;
            const CONTEXT* c = ep->ContextRecord;
            char onde[300];
            Onde(r->ExceptionAddress, onde, sizeof(onde));
            Cabecalho(f, "o jogo caiu");
            Escrever(f, "Codigo %08X em %s (thread %lu)\r\n", r->ExceptionCode, onde, GetCurrentThreadId());
            if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
                Escrever(f, "Acesso invalido: %s no endereco %llX\r\n",
                         r->ExceptionInformation[0] == 0 ? "leitura" : r->ExceptionInformation[0] == 1 ? "escrita" : "execucao",
                         static_cast<unsigned long long>(r->ExceptionInformation[1]));
            Escrever(f, "RAX %016llX RBX %016llX RCX %016llX RDX %016llX\r\n", c->Rax, c->Rbx, c->Rcx, c->Rdx);
            Escrever(f, "RSI %016llX RDI %016llX RBP %016llX RSP %016llX\r\n", c->Rsi, c->Rdi, c->Rbp, c->Rsp);
            Escrever(f, "R8  %016llX R9  %016llX R10 %016llX R11 %016llX\r\n", c->R8, c->R9, c->R10, c->R11);
            Escrever(f, "R12 %016llX R13 %016llX R14 %016llX R15 %016llX\r\n", c->R12, c->R13, c->R14, c->R15);
            Escrever(f, "Pilha:\r\n");
            Pilha(f, c);
            Escrever(f, "Ultimas excecoes graves (VEH, inclui as pegas por __try):\r\n");
            Anel(f, 0);
            CloseHandle(f);
        }
        Minidump(ep);
        Aviso(ep->ExceptionRecord->ExceptionCode, ep->ExceptionRecord->ExceptionAddress, ep->ExceptionRecord);
    }
    return s_filtroJogo ? s_filtroJogo(ep) : EXCEPTION_CONTINUE_SEARCH;
}

LPTOP_LEVEL_EXCEPTION_FILTER WINAPI Hook_SetFiltro(LPTOP_LEVEL_EXCEPTION_FILTER novo)
{
    // O jogo (ou o CRT) quer ser o filtro: guardamos o dele e ficamos na frente.
    LPTOP_LEVEL_EXCEPTION_FILTER velho = s_filtroJogo;
    if (novo != &Filtro) s_filtroJogo = novo;
    return velho;
}

} // namespace

void Instalar()
{
    AddVectoredExceptionHandler(1, &Veh);
    s_filtroJogo = SetUnhandledExceptionFilter(&Filtro);
    if (s_filtroJogo == &Filtro) s_filtroJogo = nullptr;
    TrocarImportPublico("kernel32.dll", "SetUnhandledExceptionFilter", reinterpret_cast<void*>(&Hook_SetFiltro),
                        reinterpret_cast<void**>(&s_realSetFiltro));
    TrocarImportPublico("kernel32.dll", "ExitProcess", reinterpret_cast<void*>(&Hook_Exit),
                        reinterpret_cast<void**>(&s_realExit));
    TrocarImportPublico("kernel32.dll", "TerminateProcess", reinterpret_cast<void*>(&Hook_Terminate),
                        reinterpret_cast<void**>(&s_realTerminate));
}

void Iniciar()
{
    wchar_t p[MAX_PATH];
    Caminho(p, MAX_PATH, L"txt");
    DeleteFileW(p);
    Caminho(p, MAX_PATH, L"dmp");
    DeleteFileW(p);
    Log("[crash] registrador de crash pronto (sdcoop_crash%s.txt/.dmp se o jogo cair).",
        g_copia > 1 ? ("_" + std::to_string(g_copia)).c_str() : "");
}

DWORD WINAPI ThreadCrash(LPVOID)
{
    Sleep(300);   // deixa a resposta do console sair antes
    *static_cast<volatile int*>(nullptr) = 0x5D;
    return 0;
}

void TesteCrash()
{
    Log("[crash] derrubando o jogo de proposito (teste do registrador de crash)...");
    HANDLE t = CreateThread(nullptr, 0, &ThreadCrash, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
}

void AoSair()
{
    // Saida normal nao deixa arquivo (o jogador nao precisa ver "crash" quando so fechou o jogo).
    if (s_escrevendo.load() || !GraveRecente(10000)) return;
    HANDLE f = Abrir(true);
    if (f == INVALID_HANDLE_VALUE) return;
    Cabecalho(f, "processo saindo (DLL_PROCESS_DETACH, sem excecao nao tratada)");
    Escrever(f, "Excecoes graves dos ultimos 10 s:\r\n");
    const ULONGLONG agora = GetTickCount64();
    Anel(f, agora > 10000 ? agora - 10000 : 0);
    CloseHandle(f);
}

} // namespace crash
