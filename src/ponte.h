// Ponte de controle para os testes automaticos (coopbridge do coop-anything, protocolo 1).
// TCP so em 127.0.0.1, ligada apenas com ponte=1 no sdcoop.ini (as copias de teste). Os testes em
// testes/ mandam comandos do console, leem o estado do mod e esperam eventos (as linhas do log).
#pragma once

namespace ponte {
void Iniciar();   // depois do ConfigLoad; nao faz nada com ponte=0
void Pump();      // todo quadro, no hook do Present (mesmo thread dos comandos do console)
void Parar();
}
