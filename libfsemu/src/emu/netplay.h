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

bool fse_netplay_input_event_waiting(bool (*test)(int action));
void fse_netplay_push_events(void);
/* The names of the players who have paused, NULL if no other player has. */
char *fse_netplay_paused_by(void);
/* Ends the pause of everyone. */
void fse_netplay_resume_all(void);
/* This player has paused or resumed: the others are told. */
void fse_netplay_pause_changed(bool paused);

#endif // LIBFSEMU_NETPLAY_H_
