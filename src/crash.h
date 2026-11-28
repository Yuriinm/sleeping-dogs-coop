// Registrador de crash: quando o jogo cai, grava sdcoop_crash[_N].txt (onde caiu, pilha, ultimas excecoes)
// e sdcoop_crash[_N].dmp (minidump para abrir no IDA/WinDbg), e mostra uma janela para o jogador.
// Nao usa o Log (que tem trava) nem aloca memoria no caminho do crash.
#pragma once

namespace crash {

void Instalar();        // no DllMain: VEH + filtro de excecao nao tratada (e protege o filtro contra o jogo)
void Iniciar();         // depois de saber a copia: apaga relatorios velhos desta copia
void AoSair();          // DLL_PROCESS_DETACH: anota a saida se houve excecao grave recente
void TesteCrash();      // console "teste crash agora": derruba o jogo de proposito (numa thread nova, sem __try)

} // namespace crash
