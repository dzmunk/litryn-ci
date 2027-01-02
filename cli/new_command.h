#ifndef LITRYN_NEW_COMMAND_H
#define LITRYN_NEW_COMMAND_H

/* `litryn new FILE [--starter NAME]`: FILE made a copy of one of the editor's starter files
 * (File > New), the blank one unless NAME names another, with the image files it names beside
 * it; `litryn new` alone lists the starters (PUBLISHING_SDK "Compile flags and rendering entry
 * points"). A starter is only a source file copied once: nothing links FILE back to it. Never
 * replaces a file. Exit 0, 1 when a file cannot be read or written, 2 for a usage error. */
int litryn_new_command(int argc, char **argv);
#endif
