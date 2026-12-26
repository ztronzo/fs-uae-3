#ifndef LIBFSEMU_DIALOG_H_
#define LIBFSEMU_DIALOG_H_

#include <fs/emu.h>

// void fs_emu_dialog_init();
void fs_emu_dialog_render();
void fs_emu_dialog_handle_action(int action, int state);
/* Keys and text for a dialog with a chat. Returns true when it was used. */
bool fse_dialog_handle_chat(fs_emu_event *event, int modifiers);

#endif // LIBFSEMU_DIALOG_H_
