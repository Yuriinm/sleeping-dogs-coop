// Overlay: hook do D3D11 Present + console ImGui + subclasse da janela do jogo.
#include "common.h"
#include "game.h"
#include "net.h"
#include "pausa.h"
#include "fantoche.h"
#include "npc.h"
#include "obj.h"
#include "overlay.h"
#include "ponte.h"
#include "teste.h"
#include "marcador.h"
#include "mundo.h"
#include "combate.h"
#include "crash.h"
#include "caos.h"
#include "veiculo.h"
#include "menu.h"
#include "painel.h"
#include "placar.h"
#include "pausamenu.h"
#include "saves.h"

#include <d3d11.h>
#include <dxgi.h>
#include <cstdio>
#include <vector>
#include <string>
#include <cmath>
#include "MinHook.h"
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx11.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace overlay {

typedef HRESULT(STDMETHODCALLTYPE* Present_t)(IDXGISwapChain*, UINT, UINT);
typedef HRESULT(STDMETHODCALLTYPE* ResizeBuffers_t)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);

static Present_t       oPresent = nullptr;
static ResizeBuffers_t oResizeBuffers = nullptr;

static bool                    s_ready = false;
static HWND                    s_hwnd = nullptr;
static WNDPROC                 s_origWndProc = nullptr;
static ID3D11Device*           s_dev = nullptr;
static ID3D11DeviceContext*    s_ctx = nullptr;
static ID3D11RenderTargetView* s_rtv = nullptr;
static bool                    s_open = false;
static DWORD                   s_startTick = 0;
static std::string             s_iniPath;
static char                    s_cmd[256] = "";
static char                    s_ipBuf[64] = "";
static bool                    s_scrollToBottom = true;

// ------------------------------------------------------------------ comandos
static bool s_pedirPrint = false;

// Teclas que a ponte dos testes manda para a propria janela (menus do jogo, sem mexer no PC).
static int TeclaPorNome(const char* n)
{
    if (!_stricmp(n, "enter")) return VK_RETURN;
    if (!_stricmp(n, "esc")) return VK_ESCAPE;
    if (!_stricmp(n, "espaco")) return VK_SPACE;
    if (!_stricmp(n, "cima")) return VK_UP;
    if (!_stricmp(n, "baixo")) return VK_DOWN;
    if (!_stricmp(n, "esquerda")) return VK_LEFT;
    if (!_stricmp(n, "direita")) return VK_RIGHT;
    if (!_stricmp(n, "backspace")) return VK_BACK;
    if (!_stricmp(n, "tab")) return VK_TAB;
    if (n[0] && !n[1]) return toupper(static_cast<unsigned char>(n[0]));
    return 0;
}

static int       s_teclaSolta = 0;
static LPARAM    s_teclaSoltaL = 0;
static ULONGLONG s_teclaSoltaEm = 0;

static void MandarTecla(int vk)
{
    if (!s_hwnd) { Log("[teste] sem janela ainda."); return; }
    UINT sc = MapVirtualKeyA(vk, MAPVK_VK_TO_VSC);
    LPARAM down = 1 | (static_cast<LPARAM>(sc) << 16);
    LPARAM up = down | (1LL << 30) | (1LL << 31);
    // O jogo copia a fila de teclas para o estado do controle uma vez por quadro (DxInputSystem vf2,
    // 0xA3E540). Apertar e soltar no mesmo quadro some: o soltar vai alguns quadros depois (SoltarTecla).
    if (s_teclaSolta) PostMessageA(s_hwnd, WM_KEYUP, s_teclaSolta, s_teclaSoltaL);
    PostMessageA(s_hwnd, WM_KEYDOWN, vk, down);
    s_teclaSolta = vk; s_teclaSoltaL = up; s_teclaSoltaEm = GetTickCount64() + 150;
    Log("[teste] tecla 0x%02X mandada para a janela do jogo.", vk);
}

static void SoltarTecla()
{
    if (s_teclaSolta && s_hwnd && GetTickCount64() >= s_teclaSoltaEm) {
        PostMessageA(s_hwnd, WM_KEYUP, s_teclaSolta, s_teclaSoltaL);
        s_teclaSolta = 0;
    }
}

static void RunCommand(const char* line)
{
    char cmd[64] = "", a1[128] = "", a2[64] = "";
    int n = sscanf_s(line, "%63s %127s %63s", cmd, (unsigned)sizeof(cmd), a1, (unsigned)sizeof(a1), a2, (unsigned)sizeof(a2));
    if (n <= 0) return;
    Log("> %s", line);
    if (!_stricmp(cmd, "print")) { s_pedirPrint = true; return; }
    if (!_stricmp(cmd, "ajuda") || !_stricmp(cmd, "help")) {
        Log("Comandos: pos | host [porta] | conectar <ip> [porta] | desconectar | nome <nome> | naopausar 0/1 | menusempausa 0/1 | fantoche [apagar|roupa|espelhar|parar|status] | npcs [pedestres 0/1] | veic [criar taxi|moto | motos [aqui] | apagar | entrar m|p | sair | diag] | limpar");
        Log("Portas: porta e/d/f | porta abrir <nome> [e|d] | porta fechar <nome> | portas | portas testar/parar. Combate: combate (status). Mundo: mundo | hora <0-24> | clima <0-2>. Nome do amigo: marcador 0/1 | marcador diag. Rede ruim: caos <perfil> | caos 0 | caos queda <s>. Testes: teste quebrar/consertar <...> | teste tecla <...> | teste pausamouse <y|fora|off> | teste golpe/apanhar [dano] | teste crash agora | print");
        Log("Coop: com o amigo conectado e no mapa, o fantoche dele aparece sozinho e anda/anima pela rede.");
        Log("Teste sozinho: 'host' aqui e rode netprobe.exe 127.0.0.1 7777 0 eco (ou abra uma segunda copia do jogo e use 'conectar 127.0.0.1').");
    } else if (!_stricmp(cmd, "pos")) {
        Vec3 p;
        if (game::LocalPlayerPos(p)) Log("Posicao do jogador: %.2f %.2f %.2f", p.x, p.y, p.z);
        else Log("Sem jogador (menu ou carregando).");
    } else if (!_stricmp(cmd, "host")) {
        net::Host(n >= 2 ? atoi(a1) : g_cfg.port);
    } else if (!_stricmp(cmd, "conectar") || !_stricmp(cmd, "connect")) {
        if (n < 2) { Log("Uso: conectar <ip> [porta]"); return; }
        net::Connect(a1, n >= 3 ? atoi(a2) : g_cfg.port);
    } else if (!_stricmp(cmd, "desconectar") || !_stricmp(cmd, "disconnect")) {
        net::Disconnect();
    } else if (!_stricmp(cmd, "nome")) {
        if (n < 2) { Log("Uso: nome <nome>"); return; }
        strncpy_s(g_cfg.playerName, a1, _TRUNCATE);
        ConfigSave();
        Log("Nome agora: %s", g_cfg.playerName);
    } else if (!_stricmp(cmd, "naopausar")) {
        g_cfg.noPause = n >= 2 ? atoi(a1) != 0 : !g_cfg.noPause;
        ConfigSave();
        Log("Nao pausar sem foco: %s", g_cfg.noPause ? "ligado" : "desligado");
    } else if (!_stricmp(cmd, "menusempausa")) {
        g_cfg.menuNoPause = n >= 2 ? atoi(a1) != 0 : !g_cfg.menuNoPause;
        ConfigSave();
        Log("Menu sem pausa: %s", g_cfg.menuNoPause ? "ligado" : "desligado");
    } else if (!_stricmp(cmd, "npcs")) {
        if (n < 2) npc::Status();
        else if (!_stricmp(a1, "pedestres") && n >= 3) npc::Pedestres(atoi(a2) != 0);
        else if (!_stricmp(a1, "foto") && n >= 3) npc::FotoSync(atoi(a2) != 0);
        else if (!_stricmp(a1, "separa") && n >= 3) { float m = static_cast<float>(atof(a2)); npc::RegiaoDist(m, m * 2.0f / 3.0f); }
        else if (!_stricmp(a1, "regiao") && n >= 3) npc::Regiao(atoi(a2) != 0);
        else if (!_stricmp(a1, "refazer")) npc::Refazer();
        else Log("Uso: npcs | npcs pedestres 0|1 | npcs foto 0|1 | npcs regiao 0|1 (0 = sempre juntos) | npcs separa <m> (0 = padrao 90) | npcs refazer");
    } else if (!_stricmp(cmd, "objs")) {
        if (n >= 3 && !_stricmp(a1, "diag")) obj::Diag(atoi(a2) != 0);
        else obj::Status();
    } else if (!_stricmp(cmd, "teste")) {
        if (n >= 3 && !_stricmp(a1, "quebrar")) { if (!teste::Quebrar(a2, true)) Log("Uso: teste quebrar <%s>", teste::NomesQuebras()); }
        else if (n >= 3 && !_stricmp(a1, "consertar")) { if (!teste::Quebrar(a2, false)) Log("Uso: teste consertar <%s|tudo>", teste::NomesQuebras()); }
        else if (!_stricmp(a1, "mover")) {
            float d[3] = {};
            if (sscanf_s(line, "%*s %*s %f %f %f", &d[0], &d[1], &d[2]) >= 2) fantoche::MoverJogador(d[0], d[1], d[2]);
            else Log("Uso: teste mover <dx> <dy> [dz] (metros)");
        }
        else if (!_stricmp(a1, "golpe")) combate::TesteGolpe(n >= 3 ? atoi(a2) : 0);
        else if (!_stricmp(a1, "apanhar")) combate::TesteApanhar(n >= 3 ? atoi(a2) : 0);
        else if (!_stricmp(a1, "batida")) combate::TesteBatida(n >= 3 ? atoi(a2) : 0);
        else if (!_stricmp(a1, "reacao")) combate::TesteReacao(n >= 3 ? atoi(a2) : 1);
        else if (!_stricmp(a1, "crash")) { if (n >= 3 && !_stricmp(a2, "agora")) crash::TesteCrash(); else Log("teste crash agora: FECHA O JOGO de proposito (testa o aviso de crash)."); }
        else if (n >= 3 && !_stricmp(a1, "dinheiro")) {
            // teste dinheiro <n>: grava o dinheiro do jogador (so nas copias de teste)
            const int32_t v = atoi(a2);
            if (game::GravarDinheiro(v)) Log("[teste] dinheiro = %d.", v); else Log("[teste] dinheiro: sem jogador ou exe desconhecido.");
        }
        else if (n >= 4 && !_stricmp(a1, "clique")) {
            // teste clique <x> <y>: clique do mouse na janela do jogo (pixels da area cliente)
            int x = atoi(a2), y = 0;
            sscanf_s(line, "%*s %*s %*s %d", &y);
            if (!s_hwnd) Log("[teste] sem janela ainda.");
            else {
                const LPARAM pos = MAKELPARAM(x, y);
                PostMessageA(s_hwnd, WM_LBUTTONDOWN, MK_LBUTTON, pos);
                PostMessageA(s_hwnd, WM_LBUTTONUP, 0, pos);
                Log("[teste] clique em %d %d mandado para a janela do jogo.", x, y);
            }
        }
        else if (n >= 4 && !_stricmp(a1, "tecla") && !_stricmp(a2, "tab")) {
            // teste tecla tab baixo|cima: so apertar ou so soltar (TAB segurado = placar aberto)
            char a3[16] = {};
            sscanf_s(line, "%*s %*s %*s %15s", a3, static_cast<unsigned>(sizeof(a3)));
            const LPARAM sc = static_cast<LPARAM>(MapVirtualKeyA(VK_TAB, MAPVK_VK_TO_VSC)) << 16;
            if (!s_hwnd) Log("[teste] sem janela ainda.");
            else if (!_stricmp(a3, "baixo")) PostMessageA(s_hwnd, WM_KEYDOWN, VK_TAB, 1 | sc);
            else if (!_stricmp(a3, "cima")) PostMessageA(s_hwnd, WM_KEYUP, VK_TAB, 1 | sc | (1LL << 30) | (1LL << 31));
            else Log("Uso: teste tecla tab baixo|cima");
        }
        else if (n >= 3 && !_stricmp(a1, "foco") && !_stricmp(a2, "perder")) {
            if (s_hwnd) PostMessageA(s_hwnd, WM_KILLFOCUS, 0, 0);
        }
        else if (n >= 3 && !_stricmp(a1, "pausaporta")) {
            // teste pausaporta <graus> <fov>: calibra as portas da pausa ao vivo
            double gr = 0, fv = 0;
            if (sscanf_s(line, "%*s %*s %lf %lf", &gr, &fv) == 2) pausamenu::AjustePorta(gr, fv);
        }
        else if (n >= 3 && !_stricmp(a1, "pausaflash")) {
            // teste pausaflash <caminho> [valor]: diagnostico do Flash da pausa (resultado no log)
            char c3[128] = {}, v3[64] = {};
            const int k = sscanf_s(line, "%*s %*s %127s %63s", c3, (unsigned)sizeof(c3), v3, (unsigned)sizeof(v3));
            pausamenu::FlashDeTeste(c3, k >= 2 ? v3 : nullptr);
        }
        else if (n >= 3 && !_stricmp(a1, "pausamouse")) {
            // teste pausamouse <y>|fora|off: mouse falso da pausa (espaco da lista) para o teste das portas
            if (!_stricmp(a2, "fora")) pausamenu::MouseDeTeste(true, 1e6);
            else if (!_stricmp(a2, "off")) pausamenu::MouseDeTeste(false, 0);
            else pausamenu::MouseDeTeste(true, atof(a2));
        }
        else if (n >= 3 && !_stricmp(a1, "tecla")) { int vk = TeclaPorNome(a2); if (vk) MandarTecla(vk); else Log("Uso: teste tecla <enter|esc|espaco|cima|baixo|esquerda|direita|letra>"); }
        else Log("Uso: teste quebrar <%s> | teste consertar <...|tudo> | teste tecla <enter|esc|...>", teste::NomesQuebras());
    } else if (!_stricmp(cmd, "porta") && n >= 3 && (!_stricmp(a1, "abrir") || !_stricmp(a1, "fechar"))) {
        // porta abrir <nome hex> [e|d] | porta fechar <nome hex>: como o jogador, aqui e no amigo.
        uint32_t nome = static_cast<uint32_t>(strtoul(a2, nullptr, 16));
        char lado[8] = "";
        sscanf_s(line, "%*s %*s %*s %7s", lado, (unsigned)sizeof(lado));
        int q = !_stricmp(a1, "fechar") ? 2 : (lado[0] == 'e' || lado[0] == 'E') ? 0 : (lado[0] == 'd' || lado[0] == 'D') ? 1 : -1;
        obj::MexerPorta(nome, q);
        Log("[obj] pedido: %s a porta %08X.", q == 2 ? "fechar" : "abrir", nome);
    } else if (!_stricmp(cmd, "porta")) {
        if (n >= 2 && (a1[0] == 'e' || a1[0] == 'E')) obj::TestarPorta(0);
        else if (n >= 2 && (a1[0] == 'd' || a1[0] == 'D')) obj::TestarPorta(1);
        else if (n >= 2 && (a1[0] == 'f' || a1[0] == 'F')) obj::TestarPorta(2);
        else Log("Uso: porta e (abre pela esquerda) | porta d (pela direita) | porta f (fecha): a porta mais perto");
    } else if (!_stricmp(cmd, "menu")) {
        menu::Comando(n, a1, a2);
    } else if (!_stricmp(cmd, "veic") || !_stricmp(cmd, "veiculo")) {
        veiculo::Comando(line);
    } else if (!_stricmp(cmd, "combate")) {
        combate::Status();
    } else if (!_stricmp(cmd, "marcador")) {
        if (n >= 2 && !_stricmp(a1, "diag")) marcador::Diag();
        else {
            g_cfg.marcadorAmigo = n >= 2 ? atoi(a1) != 0 : !g_cfg.marcadorAmigo;
            ConfigSave();
            Log("Nome do amigo na tela: %s", g_cfg.marcadorAmigo ? "ligado" : "desligado");
        }
    } else if (!_stricmp(cmd, "caos")) {
        caos::Comando(n, a1, a2);
    } else if (!_stricmp(cmd, "mundo")) {
        mundo::Status();
    } else if (!_stricmp(cmd, "hora")) {
        if (n >= 2) mundo::MudarHora(static_cast<float>(atof(a1))); else mundo::Status();
    } else if (!_stricmp(cmd, "clima")) {
        if (n >= 2) mundo::MudarClima(static_cast<float>(atof(a1))); else mundo::Status();
    } else if (!_stricmp(cmd, "portas")) {
        if (n >= 2 && !_stricmp(a1, "testar")) obj::TestarTodas(true);
        else if (n >= 2 && !_stricmp(a1, "parar")) obj::TestarTodas(false);
        else obj::ListarPortas();
    } else if (!_stricmp(cmd, "fantoche")) {
        if (n < 2) fantoche::Criar();
        else if (!_stricmp(a1, "apagar")) fantoche::Apagar();
            else if (!_stricmp(a1, "roupa")) fantoche::Vestir();
            else if (!_stricmp(a1, "diag")) fantoche::Diag();
        else if (!_stricmp(a1, "espelhar")) fantoche::Espelhar(true);
        else if (!_stricmp(a1, "parar")) fantoche::Espelhar(false);
        else if (!_stricmp(a1, "status")) Log("[fantoche] %s", fantoche::Status());
        else Log("Uso: fantoche | fantoche apagar | fantoche roupa | fantoche espelhar | fantoche parar | fantoche status");
    } else if (!_stricmp(cmd, "placar")) {
        if (n >= 2 && !_stricmp(a1, "abrir")) placar::Abrir();
        else if (n >= 2 && !_stricmp(a1, "fechar")) placar::Fechar();
        else Log("Uso: placar abrir | placar fechar (no jogo: segure TAB)");
    } else if (!_stricmp(cmd, "limpar") || !_stricmp(cmd, "clear")) {
        LogClearScreen();
    } else {
        Log("Comando desconhecido. Digite: ajuda");
    }
}

// ------------------------------------------------------------------ UI
static void DrawHud()
{
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    char buf[256];
    float y = 8.0f;
    if (GetTickCount() - s_startTick < 15000) {
        snprintf(buf, sizeof(buf), "sdcoop %s (%s) carregado - %s abre o console",
                 SDCOOP_VERSION, SDCOOP_PHASE, g_cfg.toggleKey == VK_F8 ? "F8" : "tecla do console");
        dl->AddText(ImVec2(9, y + 1), IM_COL32(0, 0, 0, 200), buf);
        dl->AddText(ImVec2(8, y), IM_COL32(255, 220, 80, 255), buf);
        y += 18.0f;
    }
    if (g_copia > 1) {
        snprintf(buf, sizeof(buf), "COPIA %d DO JOGO - nao salve aqui", g_copia);
        dl->AddText(ImVec2(9, y + 1), IM_COL32(0, 0, 0, 200), buf);
        dl->AddText(ImVec2(8, y), IM_COL32(255, 120, 120, 255), buf);
        y += 18.0f;
    }
    const auto& r = net::Remote();
    if (r.connected && !placar::Aberto()) {
        snprintf(buf, sizeof(buf), "Coop: %s | ping %u ms", r.name[0] ? r.name : "amigo", r.pingMs);
        dl->AddText(ImVec2(9, y + 1), IM_COL32(0, 0, 0, 200), buf);
        dl->AddText(ImVec2(8, y), IM_COL32(120, 255, 140, 255), buf);
    }
    const ImVec2 tela = ImGui::GetIO().DisplaySize;
    marcador::Desenhar(dl, tela.x, tela.y);
    pausamenu::Desenhar(ImGui::GetBackgroundDrawList(), tela.x, tela.y);   // fenix atras da lista da pausa
    painel::Desenhar(ImGui::GetBackgroundDrawList(), tela.x, tela.y);
    placar::DesenharDinheiro(ImGui::GetBackgroundDrawList(), tela.x, tela.y);
    placar::Desenhar(dl, tela.x, tela.y);   // por cima do marcador do amigo
}

static void DrawConsole()
{
    ImGui::SetNextWindowSize(ImVec2(620, 520), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(40, 40), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Sleeping Dogs Coop - console", &s_open)) { ImGui::End(); return; }

    // ---- Estado
    if (ImGui::CollapsingHeader("Estado", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::Text("Versao do mod: %s (%s)", SDCOOP_VERSION, SDCOOP_PHASE);
        ImGui::Text("Exe: %s", game::IsKnownBuild() ? "build conhecido" : "build desconhecido (modo busca)");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("SHA-256: %s", game::BuildHash());
        Vec3 p;
        if (game::LocalPlayerPos(p)) ImGui::Text("Jogador: %.2f  %.2f  %.2f", p.x, p.y, p.z);
        else ImGui::TextDisabled("Jogador: nenhum (menu ou carregando)");
        if (ImGui::Checkbox("Nao pausar quando a janela perde o foco", &g_cfg.noPause)) ConfigSave();
        if (ImGui::Checkbox("Menu (Esc), mapa e upgrades sem pausar o jogo", &g_cfg.menuNoPause)) ConfigSave();
    }

    // ---- Rede
    if (ImGui::CollapsingHeader("Rede (Radmin / IP direto)", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::InputText("Seu nome", g_cfg.playerName, sizeof(g_cfg.playerName))) ConfigSave();
        ImGui::SetNextItemWidth(120);
        if (ImGui::InputInt("Porta UDP", &g_cfg.port)) { if (g_cfg.port < 1 || g_cfg.port > 65535) g_cfg.port = 7777; ConfigSave(); }
        ImGui::Text("Status: %s", net::StatusText());
        if (net::GetMode() == net::Mode::Off) {
            if (ImGui::Button("Hospedar (host)")) net::Host(g_cfg.port);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(180);
            if (!s_ipBuf[0] && g_cfg.lastIp[0]) strncpy_s(s_ipBuf, g_cfg.lastIp, _TRUNCATE);
            ImGui::InputTextWithHint("##ip", "IP do host (26.x.x.x)", s_ipBuf, sizeof(s_ipBuf));
            ImGui::SameLine();
            if (ImGui::Button("Conectar") && s_ipBuf[0]) net::Connect(s_ipBuf, g_cfg.port);
        } else {
            if (ImGui::Button("Desconectar")) net::Disconnect();
        }
        const auto& r = net::Remote();
        if (r.connected) {
            ImGui::Text("Amigo: %s   ping: %u ms", r.name[0] ? r.name : "(sem nome)", r.pingMs);
            if (r.hasPos) {
                ImGui::Text("Posicao do amigo: %.2f  %.2f  %.2f", r.pos.x, r.pos.y, r.pos.z);
                Vec3 me;
                if (game::LocalPlayerPos(me)) {
                    float dx = r.pos.x - me.x, dy = r.pos.y - me.y, dz = r.pos.z - me.z;
                    ImGui::Text("Distancia ate o amigo: %.1f m", sqrtf(dx * dx + dy * dy + dz * dz));
                }
            } else {
                ImGui::TextDisabled("O amigo ainda nao esta no mapa.");
            }
        }
    }

    // ---- Rede ruim (simulador, para testar)
    if (ImGui::CollapsingHeader("Rede ruim (simular internet ruim)")) {
        static int s_perfilSel = 2;   // bad_wifi
        const auto& perfis = caos::Perfis();
        if (s_perfilSel >= static_cast<int>(perfis.size())) s_perfilSel = 0;
        bool ligado = caos::Ativo();
        if (ImGui::Checkbox("Ligado", &ligado)) { if (ligado) caos::Ligar(perfis[s_perfilSel].c_str()); else caos::Desligar(); }
        ImGui::SameLine();
        ImGui::SetNextItemWidth(160);
        if (ImGui::BeginCombo("Perfil", perfis[s_perfilSel].c_str())) {
            for (int i = 0; i < static_cast<int>(perfis.size()); ++i) {
                if (ImGui::Selectable(perfis[i].c_str(), i == s_perfilSel)) {
                    s_perfilSel = i;
                    if (caos::Ativo()) caos::Ligar(perfis[i].c_str());   // troca na hora
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Queda de 8 s")) caos::Queda(8.0f);
        ImGui::TextDisabled("%s", caos::Descricao(perfis[s_perfilSel]).c_str());
        if (caos::Ativo()) {
            const caos::Contadores c = caos::Ler();
            ImGui::Text("%s%s | enviados %u (perdidos %u) | recebidos %u (perdidos %u) | na fila %u",
                        caos::Perfil().c_str(), caos::EmQueda() ? " - EM QUEDA" : "", c.envVistos, c.envPerdidos,
                        c.recVistos, c.recPerdidos, c.naFila);
        }
        ImGui::TextDisabled("Afeta envio e recebimento deste PC. Ligue em um PC so (nos dois, dobra).");
    }

    // ---- Motos (teste da garupa)
    if (ImGui::CollapsingHeader("Motos (testar a garupa)")) {
        if (ImGui::Button("Todas as motos na frente de casa")) veiculo::Comando("veic motos");
        ImGui::SameLine();
        if (ImGui::Button("Na minha frente")) veiculo::Comando("veic motos aqui");
        ImGui::SameLine();
        if (ImGui::Button("Apagar as vazias")) veiculo::Comando("veic apagar");
        ImGui::TextDisabled("As 7 motos e 3 scooters do jogo, em fila (scooter nao tem garupa no jogo). Basta um PC criar: quem monta leva a moto para o amigo.");
    }

    // ---- Log + comando
    ImGui::Separator();
    float footer = ImGui::GetStyle().ItemSpacing.y + ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("log", ImVec2(0, -footer), true, ImGuiWindowFlags_HorizontalScrollbar);
    for (const auto& l : LogSnapshot()) ImGui::TextUnformatted(l.c_str());
    if (s_scrollToBottom || ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) ImGui::SetScrollHereY(1.0f);
    s_scrollToBottom = false;
    ImGui::EndChild();
    bool enter = ImGui::InputTextWithHint("##cmd", "comando (digite: ajuda)", s_cmd, sizeof(s_cmd),
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    if (enter) {
        if (s_cmd[0]) RunCommand(s_cmd);
        s_cmd[0] = 0;
        s_scrollToBottom = true;
        ImGui::SetKeyboardFocusHere(-1);
    }
    ImGui::End();
}

static void SetOpen(bool open)
{
    s_open = open;
    ImGui::GetIO().MouseDrawCursor = open;
    if (open) s_scrollToBottom = true;
}

// ------------------------------------------------------------------ janela
static bool IsInputMsg(UINT m)
{
    return (m >= WM_KEYFIRST && m <= WM_KEYLAST) || (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) ||
           m == WM_INPUT || m == WM_CHAR || m == WM_SYSCHAR;
}

// Placar do TAB so em sessao, com o jogador no mapa (no menu e carregando o LocalPlayer e nulo).
// Andando no mapa (fora do menu principal), com ou sem sessao: o TAB e do placar e o M abre o mapa.
static bool NoMapa()
{
    return game::LocalPlayer() != nullptr;
}

static LRESULT CALLBACK HookWndProc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    // Painel CO-OP MODE aberto (e console fechado): teclado e cliques vao para o painel, nao para o jogo.
    if (!s_open && painel::Entrada(m, static_cast<unsigned long long>(w), static_cast<long long>(l))) return 0;
    // Placar do TAB: segurado abre, soltar fecha; no mapa o jogo nao recebe o TAB. Perder o foco tambem fecha
    // (alt-tab com o TAB segurado: o soltar nunca chega).
    if (!s_open && w == VK_TAB && (m == WM_KEYDOWN || m == WM_KEYUP) && (placar::Aberto() || NoMapa())) {
        if (m == WM_KEYDOWN) { if (NoMapa()) placar::Abrir(); }
        else if (!teste::Quebrado(teste::Q_PLACAR_SOLTAR)) placar::Fechar();
        return 0;
    }
    // O TAB e do placar, entao o M abre o mapa: vai ao jogo como TAB (e perde a funcao original dele).
    // O soltar segue o apertar mesmo se o jogador saiu do mapa no meio, para o jogo nao ficar com o TAB preso.
    static bool s_mComoTab = false;
    if (!s_open && w == 'M' && (m == WM_KEYDOWN || m == WM_KEYUP) && (s_mComoTab || NoMapa()) &&
        !teste::Quebrado(teste::Q_MAPA_M)) {
        if (m == WM_KEYDOWN && !(l & (1LL << 30))) placar::ContarMapaM();
        s_mComoTab = (m == WM_KEYDOWN);
        const LPARAM sc = static_cast<LPARAM>(MapVirtualKeyA(VK_TAB, MAPVK_VK_TO_VSC)) << 16;
        l = (l & ~(static_cast<LPARAM>(0x1FF) << 16)) | sc;   // scancode do TAB, sem o bit de tecla estendida
        w = VK_TAB;
    }
    if ((m == WM_KILLFOCUS || (m == WM_ACTIVATE && LOWORD(w) == WA_INACTIVE) || (m == WM_ACTIVATEAPP && !w)) &&
        !teste::Quebrado(teste::Q_PLACAR_SOLTAR))
        placar::Fechar();
    switch (m) {
    case WM_ACTIVATE:
        Log("Janela: WM_ACTIVATE %s", LOWORD(w) == WA_INACTIVE ? "(perdeu o foco)" : "(ganhou o foco)");
        if (g_cfg.noPause && LOWORD(w) == WA_INACTIVE) {
            // Nao repassa ao jogo: assim ele nao entra no estado "sem foco".
            // Mas desliga o que o jogo faz quando esta ativo (prender o mouse,
            // gancho de teclado global), para nao atrapalhar as outras janelas.
            game::SetInputWindowActive(false);
            ClipCursor(nullptr);
            return 0;
        }
        break;
    case WM_ACTIVATEAPP:
        Log("Janela: WM_ACTIVATEAPP %d", (int)w);
        if (g_cfg.noPause && !w) return 0;
        break;
    case WM_KILLFOCUS:
        if (g_cfg.noPause) return 0;
        break;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if ((int)w == g_cfg.toggleKey && !(l & (1 << 30))) { SetOpen(!s_open); return 0; }
        // F: carona no veiculo do amigo (so quando tem um perto; senao a tecla vai para o jogo).
        if ((int)w == 'F' && !s_open && !(l & (1 << 30)) && veiculo::TeclaCarona()) return 0;
        break;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        if ((int)w == g_cfg.toggleKey) return 0;
        break;
    }

    if (s_ready && s_open) {
        ImGui_ImplWin32_WndProcHandler(h, m, w, l);
        if (IsInputMsg(m)) {
            if (m == WM_INPUT) return DefWindowProcA(h, m, w, l);
            return 0; // console aberto: o jogo nao recebe teclado/mouse
        }
    }
    // Placar do TAB aberto: o jogador continua jogando (teclas e mouse seguem para o jogo).
    if (placar::Aberto() && IsInputMsg(m)) {
        if (teste::Quebrado(teste::Q_PLACAR_TRAVA)) return 0;
        if (m == WM_KEYDOWN || m == WM_KEYUP) placar::ContarTecla();
    }
    return CallWindowProcA(s_origWndProc, h, m, w, l);
}

// ------------------------------------------------------------------ D3D11
static void CreateRTV(IDXGISwapChain* sc)
{
    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back)) && back) {
        s_dev->CreateRenderTargetView(back, nullptr, &s_rtv);
        back->Release();
    }
}

static bool InitImGui(IDXGISwapChain* sc)
{
    if (FAILED(sc->GetDevice(__uuidof(ID3D11Device), (void**)&s_dev)) || !s_dev) return false;
    s_dev->GetImmediateContext(&s_ctx);
    DXGI_SWAP_CHAIN_DESC d{};
    sc->GetDesc(&d);
    s_hwnd = d.OutputWindow;

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    char dir[MAX_PATH];
    WideCharToMultiByte(CP_UTF8, 0, g_modDir.c_str(), -1, dir, MAX_PATH, nullptr, nullptr);
    s_iniPath = std::string(dir) + "\\sdcoop_imgui.ini";
    io.IniFilename = s_iniPath.c_str();
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ImGui::StyleColorsDark();
    ImGui::GetStyle().WindowRounding = 4.0f;
    painel::IniciarFontes(io, static_cast<float>(d.BufferDesc.Height));
    painel::IniciarGrafico(s_dev);
    placar::IniciarGrafico(s_dev);

    ImGui_ImplWin32_Init(s_hwnd);
    ImGui_ImplDX11_Init(s_dev, s_ctx);

    s_origWndProc = (WNDPROC)SetWindowLongPtrA(s_hwnd, GWLP_WNDPROC, (LONG_PTR)HookWndProc);
    s_startTick = GetTickCount();
    Log("Overlay pronto (janela 0x%p, %ux%u).", s_hwnd, d.BufferDesc.Width, d.BufferDesc.Height);
    if (g_cfg.autoHost) net::Host(g_cfg.port);
    return true;
}

// ------------------------------------------------------------ print de dentro do jogo
// Le uma textura (1 amostra) pela CPU e grava um BMP. maxLargura > 0: reduz (pega 1 pixel a cada N) ate caber;
// quieto: sem linha no log (miniatura do lobby). O Map espera a GPU: so chamar quando precisa do arquivo.
static void GravarTextura(ID3D11Texture2D* fonte, const std::wstring& path, UINT maxLargura, bool quieto)
{
    D3D11_TEXTURE2D_DESC d{};
    fonte->GetDesc(&d);
    D3D11_TEXTURE2D_DESC st = d;
    st.SampleDesc.Count = 1; st.SampleDesc.Quality = 0; st.Usage = D3D11_USAGE_STAGING;
    st.BindFlags = 0; st.CPUAccessFlags = D3D11_CPU_ACCESS_READ; st.MiscFlags = 0; st.MipLevels = 1; st.ArraySize = 1;
    ID3D11Texture2D* stg = nullptr;
    if (SUCCEEDED(s_dev->CreateTexture2D(&st, nullptr, &stg))) {
        s_ctx->CopyResource(stg, fonte);
        D3D11_MAPPED_SUBRESOURCE m{};
        if (SUCCEEDED(s_ctx->Map(stg, 0, D3D11_MAP_READ, 0, &m))) {
            const UINT passo = maxLargura ? (d.Width + maxLargura - 1) / maxLargura : 1;
            const UINT w = d.Width / passo, h = d.Height / passo, linha = (w * 3 + 3) & ~3u;
            std::vector<uint8_t> img(static_cast<size_t>(linha) * h);
            const bool bgra = d.Format == DXGI_FORMAT_B8G8R8A8_UNORM || d.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || d.Format == DXGI_FORMAT_B8G8R8X8_UNORM;
            const bool r10 = d.Format == DXGI_FORMAT_R10G10B10A2_UNORM;
            for (UINT y = 0; y < h; ++y) {
                const uint8_t* src = static_cast<const uint8_t*>(m.pData) + static_cast<size_t>(m.RowPitch) * y * passo;
                uint8_t* dst = img.data() + static_cast<size_t>(linha) * (h - 1 - y);
                for (UINT x = 0; x < w; ++x) {
                    uint32_t px; memcpy(&px, src + static_cast<size_t>(x) * passo * 4, 4);
                    uint8_t r, g, b;
                    if (r10) { r = (px & 1023) >> 2; g = ((px >> 10) & 1023) >> 2; b = ((px >> 20) & 1023) >> 2; }
                    else if (bgra) { b = px & 255; g = (px >> 8) & 255; r = (px >> 16) & 255; }
                    else { r = px & 255; g = (px >> 8) & 255; b = (px >> 16) & 255; }
                    dst[x * 3] = b; dst[x * 3 + 1] = g; dst[x * 3 + 2] = r;
                }
            }
            s_ctx->Unmap(stg, 0);
            FILE* f = nullptr;
            if (_wfopen_s(&f, path.c_str(), L"wb") == 0 && f) {
                BITMAPFILEHEADER fh{}; BITMAPINFOHEADER ih{};
                fh.bfType = 0x4D42; fh.bfOffBits = sizeof(fh) + sizeof(ih); fh.bfSize = fh.bfOffBits + static_cast<DWORD>(img.size());
                ih.biSize = sizeof(ih); ih.biWidth = w; ih.biHeight = h; ih.biPlanes = 1; ih.biBitCount = 24; ih.biSizeImage = static_cast<DWORD>(img.size());
                fwrite(&fh, sizeof(fh), 1, f); fwrite(&ih, sizeof(ih), 1, f); fwrite(img.data(), 1, img.size(), f);
                fclose(f);
                if (!quieto) Log("print salvo (%ux%u, formato %d).", w, h, static_cast<int>(d.Format));
            }
        } else Log("print: falha no Map.");
        stg->Release();
    } else Log("print: falha ao criar a textura (formato %d).", static_cast<int>(d.Format));
}

// Copia o backbuffer (resolvendo o MSAA) para *destino, uma textura so da GPU com o mesmo tamanho e formato
// (recriada se mudar). Nao trava a CPU: serve para guardar o print do mundo a cada poucos segundos.
static bool CopiarBackbuffer(IDXGISwapChain* sc, ID3D11Texture2D** destino)
{
    ID3D11Texture2D* back = nullptr;
    if (FAILED(sc->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&back)) || !back) { Log("print: sem backbuffer."); return false; }
    D3D11_TEXTURE2D_DESC d{};
    back->GetDesc(&d);
    D3D11_TEXTURE2D_DESC r = d;
    r.SampleDesc.Count = 1; r.SampleDesc.Quality = 0; r.Usage = D3D11_USAGE_DEFAULT;
    r.BindFlags = 0; r.CPUAccessFlags = 0; r.MiscFlags = 0; r.MipLevels = 1; r.ArraySize = 1;
    if (*destino) {
        D3D11_TEXTURE2D_DESC a{};
        (*destino)->GetDesc(&a);
        if (a.Width != r.Width || a.Height != r.Height || a.Format != r.Format) { (*destino)->Release(); *destino = nullptr; }
    }
    if (!*destino && FAILED(s_dev->CreateTexture2D(&r, nullptr, destino))) {
        *destino = nullptr;
        back->Release();
        Log("print: falha ao criar a copia do backbuffer (formato %d).", static_cast<int>(d.Format));
        return false;
    }
    if (d.SampleDesc.Count > 1) s_ctx->ResolveSubresource(*destino, 0, back, 0, d.Format);
    else s_ctx->CopyResource(*destino, back);
    back->Release();
    return true;
}

// Print da tela agora (sdcoop_print_N.bmp na pasta do jogo, ou a miniatura do lobby com a quebra minisave).
static void SalvarPrint(IDXGISwapChain* sc, const std::wstring& path, UINT maxLargura, bool quieto)
{
    ID3D11Texture2D* copia = nullptr;
    if (CopiarBackbuffer(sc, &copia)) GravarTextura(copia, path, maxLargura, quieto);
    if (copia) copia->Release();
}

// ------------------------------------------------------------ comandos por arquivo
// Para testar de fora (as duas copias no mesmo PC): cada linha de sdcoop_cmd_N.txt vira um comando do console.
static void LerComandosDoArquivo()
{
    static DWORD ult = 0;
    DWORD agora = GetTickCount();
    if (agora - ult < 250) return;
    ult = agora;
    std::wstring path = g_modDir + L"\\sdcoop_cmd_" + std::to_wstring(g_copia) + L".txt";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return;
    std::vector<std::string> linhas;
    char buf[256];
    while (fgets(buf, sizeof(buf), f)) {
        size_t n = strlen(buf);
        while (n && (buf[n - 1] == 0x0A || buf[n - 1] == 0x0D || buf[n - 1] == ' ')) buf[--n] = 0;
        if (n) linhas.emplace_back(buf);
    }
    fclose(f);
    _wremove(path.c_str());
    for (auto& l : linhas) RunCommand(l.c_str());
}

static HRESULT STDMETHODCALLTYPE hkPresent(IDXGISwapChain* sc, UINT sync, UINT flags)
{
    static bool failed = false;
    if (!s_ready && !failed) {
        s_ready = InitImGui(sc);
        if (!s_ready) { failed = true; Log("Falha ao iniciar o overlay."); }
    }

    menu::TickRede();
    net::Tick();
    pausa::Tick();
    LerComandosDoArquivo();
    ponte::Pump();
    SoltarTecla();

    if (s_ready) {
        if (!s_rtv) CreateRTV(sc);
        // Miniatura do lobby = como o mundo estava quando o jogo gravou o save (manual ou autosave).
        // Print do mundo (sem o overlay e sem menu aberto) a cada 5 s, guardado so na GPU; quando a data de um
        // arquivo de save muda, esse print e gravado em sdcoop_lobby.bmp. Ver docs/MODLOG.md "Miniatura na hora do save".
        static ULONGLONG proxMundo = 0, proxSave = 0;
        static uint64_t ultSave = 0;
        static bool temMundo = false;
        static ID3D11Texture2D* mundoTex = nullptr;   // ultimo print do mundo, so na GPU
        Vec3 pj{};
        if (!menu::NaTelaDoMenu() && game::LocalPlayerPos(pj)) {
            const ULONGLONG agora = GetTickCount64();
            const std::wstring lobby = g_modDir + L"\\sdcoop_lobby.bmp";
            if (!proxMundo) { proxMundo = agora + 5000; proxSave = agora; ultSave = saves::UltimaGravacao(); temMundo = false; Log("[mini] no mapa: print do mundo a cada 5 s, miniatura no proximo save."); }
            if (teste::Quebrado(teste::Q_MINI_SAVE)) {
                if (agora >= proxMundo) { SalvarPrint(sc, lobby, 480, true); proxMundo = agora + 15000; Log("[mini] (quebra minisave) miniatura sem esperar o save."); }
            } else {
                if (agora >= proxMundo && !pausa::MenuOpen()) { temMundo = CopiarBackbuffer(sc, &mundoTex); proxMundo = agora + 5000; }
                if (agora >= proxSave) {
                    proxSave = agora + 1000;
                    const uint64_t g = saves::UltimaGravacao();
                    if (g > ultSave) {
                        ultSave = g;
                        if (temMundo && mundoTex) { GravarTextura(mundoTex, lobby, 480, true); Log("[mini] o jogo salvou: miniatura do lobby atualizada."); }
                        else Log("[mini] o jogo salvou, mas ainda nao ha print do mundo desta sessao: miniatura mantida.");
                    }
                }
            }
        } else proxMundo = 0;
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        DrawHud();
        if (s_open) DrawConsole();
        if (!s_open && ImGui::GetIO().MouseDrawCursor) SetOpen(false); // fechado pelo X
        ImGui::Render();
        if (s_rtv) {
            s_ctx->OMSetRenderTargets(1, &s_rtv, nullptr);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        }
        if (s_pedirPrint) { s_pedirPrint = false; SalvarPrint(sc, g_modDir + L"\\sdcoop_print_" + std::to_wstring(g_copia) + L".bmp", 0, false); }
    }
    return oPresent(sc, sync, flags);
}

static HRESULT STDMETHODCALLTYPE hkResizeBuffers(IDXGISwapChain* sc, UINT n, UINT w, UINT h, DXGI_FORMAT f, UINT fl)
{
    if (s_rtv) { s_rtv->Release(); s_rtv = nullptr; }
    HRESULT hr = oResizeBuffers(sc, n, w, h, f, fl);
    Log("Resolucao mudou: %ux%u", w, h);
    return hr;
}

// Cria um device/swapchain temporario so para ler a vtable do IDXGISwapChain.
static bool GetSwapChainVtable(void**& vt, IDXGISwapChain*& sc, ID3D11Device*& dev, ID3D11DeviceContext*& ctx, HWND& wnd)
{
    wnd = CreateWindowExW(0, L"STATIC", L"sdcoop_dummy", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64,
                          nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!wnd) return false;
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 1;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = wnd;
    d.SampleDesc.Count = 1;
    d.Windowed = TRUE;
    d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    D3D_FEATURE_LEVEL fl;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                               D3D11_SDK_VERSION, &d, &sc, &dev, &fl, &ctx);
    if (FAILED(hr))
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                                           D3D11_SDK_VERSION, &d, &sc, &dev, &fl, &ctx);
    if (FAILED(hr)) { DestroyWindow(wnd); return false; }
    vt = *reinterpret_cast<void***>(sc);
    return true;
}

void Executar(const char* linha) { RunCommand(linha); }
void PedirPrint() { s_pedirPrint = true; }
bool ConsoleAberto() { return s_open; }

void MandarTexto(const char* texto, int apagar, bool enter)
{
    if (!s_hwnd) { Log("[teste] sem janela ainda."); return; }
    for (int i = 0; i < apagar; ++i) PostMessageA(s_hwnd, WM_KEYDOWN, VK_BACK, 1);
    for (const char* c = texto; c && *c; ++c) PostMessageA(s_hwnd, WM_CHAR, static_cast<unsigned char>(*c), 1);
    if (enter) PostMessageA(s_hwnd, WM_KEYDOWN, VK_RETURN, 1);
}

bool Install()
{
    void** vt = nullptr;
    IDXGISwapChain* sc = nullptr;
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    HWND wnd = nullptr;
    if (!GetSwapChainVtable(vt, sc, dev, ctx, wnd)) { Log("Nao consegui criar o D3D11 temporario."); return false; }
    void* present = vt[8];
    void* resize  = vt[13];
    sc->Release(); ctx->Release(); dev->Release(); DestroyWindow(wnd);

    if (MH_Initialize() != MH_OK) { Log("MinHook: falha ao iniciar."); return false; }
    if (MH_CreateHook(present, &hkPresent, (void**)&oPresent) != MH_OK ||
        MH_CreateHook(resize, &hkResizeBuffers, (void**)&oResizeBuffers) != MH_OK) {
        Log("MinHook: falha ao criar os hooks do D3D11.");
        return false;
    }
    MH_EnableHook(MH_ALL_HOOKS);
    Log("Hooks do D3D11 instalados (Present e ResizeBuffers).");
    return true;
}

} // namespace overlay
