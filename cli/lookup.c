#include "lookup.h"
#include "command_names.h"
#include "language_service.h"
#include <stdio.h>
#include <string.h>

static const char *card_text(void)
{
    static const unsigned char card[] = {
#include "ai_card.inc"
        0};
    return (const char *)card;
}

bool litryn_lookup(litryn_json_writer *w, const char *name, const char *option)
{
    if (!name)
    {
        if (option)
        {
            litryn_json_put(w, "Give the command name with the option.\n");
            return false;
        }
        const char *card = card_text();
        litryn_json_bytes(w, card, strlen(card));
        litryn_json_put(w, "\n## Built-in commands\n\n");
        for (size_t i = 0; litryn_command_at(i); ++i)
        {
            const litryn_built_in_command *c = litryn_command_at(i);
            litryn_json_put(w, "\\%-18s %s\n", c->name, c->means);
        }
        return w->status == LITRYN_OK;
    }
    name += name[0] == '\\';
    if (!litryn_language_lookup(w, name, option))
    {
        litryn_json_put(w, "Unknown command or option. Run litryn lookup to list the commands.\n");
        return false;
    }
    return true;
}

int litryn_lookup_command(int argc, char **argv)
{
    if (argc == 1 && !strcmp(argv[0], "--card"))
    {
        return fputs(card_text(), stdout) == EOF ? 1 : 0;
    }
    const bool help = argc == 1 && !strcmp(argv[0], "--help");
    if (help || argc > 2)
    {
        fputs(
            "Usage: litryn lookup [NAME [OPTION]]\n"
            "       litryn lookup --card\n"
            "With no name, show the language card and command list. --card prints just the card.\n",
            help ? stdout : stderr);
        return help ? 0 : 2;
    }
    litryn_vector answer = {0};
    litryn_json_writer w = {.out = &answer, .limit = SIZE_MAX};
    if (litryn_vector_init(&answer, litryn_allocator_system(), 1, 1) != LITRYN_OK)
    {
        return 1;
    }
    const bool found = litryn_lookup(&w, argc ? argv[0] : NULL, argc == 2 ? argv[1] : NULL);
    const bool sent = w.status == LITRYN_OK && fwrite(answer.data, 1, answer.length,
                                                      found ? stdout : stderr) == answer.length;
    litryn_vector_destroy(&answer);
    return !sent ? 1 : found ? 0 : 2;
}
