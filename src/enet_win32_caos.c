/* win32.c do ENet com as funcoes de socket renomeadas: src/caos.cpp poe a "rede ruim" no meio
   (enet_socket_send / enet_socket_receive chamam as _real quando o caos esta desligado). */
#define enet_socket_send    enet_socket_send_real
#define enet_socket_receive enet_socket_receive_real
#include "../third_party/enet/win32.c"
