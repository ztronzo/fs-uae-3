#ifndef LIBFSEMU_NETPLAY_H_
#define LIBFSEMU_NETPLAY_H_

#include <fs/emu.h>

int fs_emu_netplay_connect();
void fs_emu_netplay_start();
int fs_emu_netplay_send_input_event(int input_event);
void fse_init_netplay();
int fs_emu_netplay_wait_for_frame(int frame);
extern int g_fs_emu_netplay_player;
/* Before the game has started: how many players are connected and wanted, and
 * the seconds until it can start without the others. Returns false when the
 * server does not tell who is connected. */
bool fse_netplay_waiting_info(int *connected, int *players, int *start_in);

#endif // LIBFSEMU_NETPLAY_H_
