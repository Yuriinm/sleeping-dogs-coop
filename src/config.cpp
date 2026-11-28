#include "common.h"

Config g_cfg;
static std::wstring s_path;

static int ReadInt(const wchar_t* key, int def)
{
    return (int)GetPrivateProfileIntW(L"sdcoop", key, def, s_path.c_str());
}

static void ReadStr(const wchar_t* key, char* out, size_t n, const char* def)
{
    wchar_t w[256];
    wchar_t wdef[256];
    MultiByteToWideChar(CP_UTF8, 0, def, -1, wdef, 256);
    GetPrivateProfileStringW(L"sdcoop", key, wdef, w, 256, s_path.c_str());
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)n, nullptr, nullptr);
}

static void WriteStr(const wchar_t* key, const char* v)
{
    wchar_t w[256];
    MultiByteToWideChar(CP_UTF8, 0, v, -1, w, 256);
    WritePrivateProfileStringW(L"sdcoop", key, w, s_path.c_str());
}

void ConfigLoad(const std::wstring& path)
{
    s_path = path;
    g_cfg.toggleKey = ReadInt(L"tecla_console", VK_F8);
    g_cfg.noPause   = ReadInt(L"nao_pausar_sem_foco", 1) != 0;
    g_cfg.menuNoPause = ReadInt(L"menu_sem_pausa", 1) != 0;
    g_cfg.port      = ReadInt(L"porta", 7777);
    g_cfg.portaAnuncio = ReadInt(L"porta_anuncio", 7778);
    g_cfg.autoHost  = ReadInt(L"host_automatico", 0) != 0;
    g_cfg.variasCopias = ReadInt(L"varias_copias", 1) != 0;
    g_cfg.avisoCrash = ReadInt(L"aviso_crash", 1) != 0;
    g_cfg.marcadorAmigo = ReadInt(L"nome_do_amigo", 1) != 0;
    ReadStr(L"nome", g_cfg.playerName, sizeof(g_cfg.playerName), "Jogador");
    ReadStr(L"ultimo_ip", g_cfg.lastIp, sizeof(g_cfg.lastIp), "");
    ReadStr(L"personagem", g_cfg.personagem, sizeof(g_cfg.personagem), "WEI SHEN");
    // So para as copias de teste (o lancador escreve). Nao entram no ConfigSave: a instalacao de jogar
    // nunca ganha essas chaves sozinha.
    g_cfg.ponte      = ReadInt(L"ponte", 0) != 0;
    g_cfg.pontePorta = ReadInt(L"ponte_porta", 0);
    // Garante que o arquivo exista com os valores atuais.
    ConfigSave();
}

void ConfigSave()
{
    wchar_t num[32];
    swprintf_s(num, L"%d", g_cfg.toggleKey);
    WritePrivateProfileStringW(L"sdcoop", L"tecla_console", num, s_path.c_str());
    WritePrivateProfileStringW(L"sdcoop", L"nao_pausar_sem_foco", g_cfg.noPause ? L"1" : L"0", s_path.c_str());
    WritePrivateProfileStringW(L"sdcoop", L"menu_sem_pausa", g_cfg.menuNoPause ? L"1" : L"0", s_path.c_str());
    swprintf_s(num, L"%d", g_cfg.port);
    WritePrivateProfileStringW(L"sdcoop", L"porta", num, s_path.c_str());
    swprintf_s(num, L"%d", g_cfg.portaAnuncio);
    WritePrivateProfileStringW(L"sdcoop", L"porta_anuncio", num, s_path.c_str());
    WritePrivateProfileStringW(L"sdcoop", L"host_automatico", g_cfg.autoHost ? L"1" : L"0", s_path.c_str());
    WritePrivateProfileStringW(L"sdcoop", L"varias_copias", g_cfg.variasCopias ? L"1" : L"0", s_path.c_str());
    WritePrivateProfileStringW(L"sdcoop", L"aviso_crash", g_cfg.avisoCrash ? L"1" : L"0", s_path.c_str());
    WritePrivateProfileStringW(L"sdcoop", L"nome_do_amigo", g_cfg.marcadorAmigo ? L"1" : L"0", s_path.c_str());
    WriteStr(L"nome", g_cfg.playerName);
    WriteStr(L"ultimo_ip", g_cfg.lastIp);
    WriteStr(L"personagem", g_cfg.personagem);
}
