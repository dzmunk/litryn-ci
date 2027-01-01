#include "language_workspace.h"
#include "platform.h"
#include <string.h>

litryn_result litryn_language_workspace_init(litryn_language_workspace *w,
                                             litryn_allocator allocator)
{
    *w = (litryn_language_workspace){.allocator = allocator, .main = ""};
    litryn_result r = litryn_language_files_init(&w->files, allocator);
    r = r == LITRYN_OK ? litryn_vector_init(&w->folders, allocator, sizeof(const char *),
                                            _Alignof(const char *))
                       : r;
    return r == LITRYN_OK
               ? litryn_vector_init(&w->projects, allocator, sizeof(litryn_language_project *),
                                    _Alignof(litryn_language_project *))
               : r;
}

void litryn_language_workspace_destroy(litryn_language_workspace *w)
{
    litryn_language_project **projects = w->projects.data;
    for (size_t i = 0; i < w->projects.length; ++i)
    {
        litryn_language_project_destroy(projects[i]);
    }
    litryn_vector_destroy(&w->projects);
    litryn_vector_destroy(&w->folders);
    litryn_language_files_destroy(&w->files);
}

litryn_result litryn_language_workspace_folder(litryn_language_workspace *w, const char *uri,
                                               bool open)
{
    litryn_spelling path;
    litryn_spelling_init(&path, w->allocator);
    litryn_result r;
    const char *held = "";
    const bool file = litryn_language_uri_path(uri, &path, &r);
    while (path.length && path.bytes[path.length - 1] == '/')
    {
        litryn_spelling_cut(&path, path.length - 1);
    }
    r = file ? litryn_held_names_copy(&w->files.names, path.bytes, &held) : r;
    litryn_spelling_destroy(&path);
    const char **folders = w->folders.data;
    size_t at = 0;
    while (at < w->folders.length && folders[at] != held)
    {
        ++at;
    }
    if (r != LITRYN_OK || !file || open == (at < w->folders.length))
    {
        return r;
    }
    w->unsettled = true;
    if (open)
    {
        return litryn_vector_append(&w->folders, &held, 1);
    }
    folders[at] = folders[--w->folders.length];
    return LITRYN_OK;
}

litryn_result litryn_language_workspace_set_main(litryn_language_workspace *w, const char *path)
{
    litryn_spelling whole;
    litryn_spelling_init(&whole, w->allocator);
    litryn_result r = LITRYN_OK;
    const bool absolute = path[0] == '/' || (path[0] && path[1] == ':');
    if (path[0] && !absolute && w->folders.length)
    {
        r = litryn_spelling_add(&whole, ((const char *const *)w->folders.data)[0]);
        r = r == LITRYN_OK ? litryn_spelling_add(&whole, "/") : r;
    }
    r = r == LITRYN_OK ? litryn_spelling_add(&whole, path) : r;
    r = r == LITRYN_OK ? litryn_held_names_copy(&w->files.names, whole.bytes, &w->main) : r;
    litryn_spelling_destroy(&whole);
    w->unsettled = true;
    return r;
}

/* A file was edited, opened or closed (litryn_language_project_touch). */
static void touch(litryn_language_workspace *w, litryn_language_file *file,
                  const litryn_text_transition *edited)
{
    litryn_language_project **projects = w->projects.data;
    for (size_t i = 0; i < w->projects.length; ++i)
    {
        litryn_language_project_touch(projects[i], file, edited);
    }
    w->unsettled |= !edited;
}

litryn_result litryn_language_workspace_open(litryn_language_workspace *w, const char *uri,
                                             const void *bytes, size_t length, size_t version)
{
    litryn_language_file *file = NULL;
    litryn_result r = litryn_language_file_named(&w->files, uri, &file);
    if (r != LITRYN_OK)
    {
        return r;
    }
    r = litryn_language_file_open(&w->files, file, uri, bytes, length);
    file->version = version;
    litryn_vector_clear(&file->told); /* The client hears of it even that nothing is wrong. */
    touch(w, file, NULL);
    return r;
}

void litryn_language_workspace_close(litryn_language_workspace *w, litryn_language_file *file)
{
    litryn_language_file_close(file);
    touch(w, file, NULL);
}

litryn_result litryn_language_workspace_edit(litryn_language_workspace *w,
                                             litryn_language_file *file,
                                             const litryn_source_edit *edits, size_t count,
                                             bool *made)
{
    const litryn_u64 naming = file->naming;
    const litryn_result r = litryn_language_file_edit(file, edits, count, made);
    if (*made)
    {
        touch(w, file, &file->text.edited);
        w->unsettled |= file->naming != naming;
    }
    return r;
}

void litryn_language_workspace_look(litryn_language_workspace *w)
{
    litryn_language_project **projects = w->projects.data;
    for (size_t i = 0; i < w->projects.length; ++i)
    {
        litryn_language_project_look(projects[i]);
    }
    w->unsettled = true;
}

/* The document whose main file is `main`, read as it is now, made when it is not there. */
static litryn_result project_of(litryn_language_workspace *w, litryn_language_file *main,
                                litryn_language_project **out)
{
    litryn_language_project *project = NULL;
    litryn_language_project **projects = w->projects.data;
    for (size_t i = 0; i < w->projects.length && !project; ++i)
    {
        project = litryn_language_project_main(projects[i]) == main ? projects[i] : NULL;
    }
    litryn_result r = LITRYN_OK;
    if (!project)
    {
        r = litryn_language_project_create(w->allocator, &w->files, main, &project);
        r = r == LITRYN_OK ? litryn_vector_append(&w->projects, &project, 1) : r;
        if (r != LITRYN_OK)
        {
            litryn_language_project_destroy(project);
            return r;
        }
    }
    r = litryn_language_project_stale(project) ? litryn_language_project_read(project) : r;
    *out = project;
    return r;
}

/* `*out` is `main` when the document it is the main file of includes or uses `file`. */
static litryn_result try_main(litryn_language_workspace *w, litryn_language_file *main,
                              const litryn_language_file *file, litryn_language_file **out)
{
    if (main == file)
    {
        return LITRYN_OK;
    }
    litryn_language_project *project = NULL;
    const litryn_result r = project_of(w, main, &project);
    *out = r == LITRYN_OK && litryn_language_project_holds(project, file) ? main : *out;
    return r;
}

/* Whether the file at `path` may include or use another, as far as its bytes tell. */
static litryn_result may_name(litryn_allocator allocator, const char *path, bool *out)
{
    static const char *const words[] = {"\\include", "\\use"};
    litryn_vector bytes = {0};
    const litryn_result r = litryn_platform_read_file(allocator, path, SIZE_MAX, &bytes, NULL);
    *out = false;
    for (size_t k = 0; k < sizeof(words) / sizeof(*words); ++k)
    {
        const size_t length = strlen(words[k]);
        const char *text = bytes.data;
        for (size_t at = 0; !*out && at + length <= bytes.length; ++at)
        {
            *out = text[at] == '\\' && !memcmp(text + at, words[k], length);
        }
    }
    litryn_vector_destroy(&bytes);
    return r == LITRYN_ERROR_OUT_OF_MEMORY ? r : LITRYN_OK;
}

/* Looks for a file's main file among the Litryn files that stand in `folder` itself, in order of
 * their names. */
static litryn_result look_in(litryn_language_workspace *w, litryn_spelling *folder,
                             const litryn_language_file *file, litryn_language_file **out)
{
    static const char ending[] = ".litryn";
    const size_t base = folder->length;
    litryn_vector names = {0};
    litryn_platform_status status;
    litryn_result r =
        litryn_platform_list_directory(w->allocator, base ? folder->bytes : "/", &names);
    const char *name = names.data;
    const char *end = name ? name + names.length : NULL;
    r = r == LITRYN_ERROR_OUT_OF_MEMORY ? r : LITRYN_OK;
    for (; r == LITRYN_OK && !*out && name != end; name += strlen(name) + 1)
    {
        const size_t length = strlen(name);
        if (length < sizeof(ending) || strcmp(name + length - (sizeof(ending) - 1), ending))
        {
            continue;
        }
        bool names_files = false;
        litryn_language_file *main = NULL;
        litryn_spelling_cut(folder, base);
        r = litryn_spelling_add(folder, "/");
        r = r == LITRYN_OK ? litryn_spelling_add(folder, name) : r;
        /* No link leads out of the folder. */
        const bool plain = r == LITRYN_OK && litryn_platform_link_status(folder->bytes, &status) &&
                           status.kind == LITRYN_PLATFORM_REGULAR;
        r = plain ? may_name(w->allocator, folder->bytes, &names_files) : r;
        r = names_files ? litryn_language_file_at(&w->files, folder->bytes, &main) : r;
        r = main && !main->open ? try_main(w, main, file, out) : r;
    }
    litryn_vector_destroy(&names);
    litryn_spelling_cut(folder, base);
    return r;
}

/* The length of the path of the innermost folder the client has open that holds `path`; SIZE_MAX
 * when none does. */
static size_t folder_of(const litryn_language_workspace *w, const char *path)
{
    const char *const *folders = w->folders.data;
    size_t found = SIZE_MAX;
    for (size_t i = 0; i < w->folders.length; ++i)
    {
        const size_t length = strlen(folders[i]);
        found = !strncmp(path, folders[i], length) && path[length] == '/' &&
                        (found == SIZE_MAX || length > found)
                    ? length
                    : found;
    }
    return found;
}

/* The main file on the disk, not open, of a file: in its own folder, else in one above it up to
 * the folder the client has open. */
static litryn_result look_for_main(litryn_language_workspace *w, const litryn_language_file *file,
                                   litryn_language_file **out)
{
    const char *slash = litryn_platform_last_separator(file->path);
    if (!slash)
    {
        return LITRYN_OK;
    }
    const size_t top = folder_of(w, file->path);
    litryn_spelling folder;
    litryn_spelling_init(&folder, w->allocator);
    litryn_result r = litryn_spelling_append(&folder, file->path, (size_t)(slash - file->path));
    while (r == LITRYN_OK)
    {
        r = look_in(w, &folder, file, out);
        slash = litryn_platform_last_separator(folder.bytes);
        if (*out || !slash || top == SIZE_MAX || folder.length <= top)
        {
            break;
        }
        litryn_spelling_cut(&folder, (size_t)(slash - folder.bytes));
    }
    litryn_spelling_destroy(&folder);
    return r;
}

/* The main file of the document `file` is part of, NULL when none is found: the one the settings
 * name, else an open one, the first by its path, else one on the disk. */
static litryn_result main_above(litryn_language_workspace *w, const litryn_language_file *file,
                                litryn_language_file **out)
{
    *out = NULL;
    litryn_result r = LITRYN_OK;
    if (w->main[0])
    {
        litryn_language_file *set = NULL;
        r = litryn_language_file_at(&w->files, w->main, &set);
        r = r == LITRYN_OK ? try_main(w, set, file, out) : r;
    }
    litryn_language_file *first = NULL;
    for (size_t i = 0; r == LITRYN_OK && !*out && i < w->files.all.length; ++i)
    {
        litryn_language_file *main = ((litryn_language_file **)w->files.all.data)[i];
        litryn_language_file *holds = NULL;
        if (main->open && main->names_files && main->path[0])
        {
            r = try_main(w, main, file, &holds);
        }
        first = holds && (!first || strcmp(holds->path, first->path) < 0) ? holds : first;
    }
    *out = *out ? *out : first;
    return r == LITRYN_OK && !*out ? look_for_main(w, file, out) : r;
}

/* The main file of the document an open file is part of: itself when it declares one or no other
 * is found, else the one that includes it, or that includes that, up to the last. */
static litryn_result find_main(litryn_language_workspace *w, litryn_language_file *file,
                               litryn_language_file **out)
{
    *out = file;
    litryn_result r = LITRYN_OK;
    for (size_t climbed = 0; r == LITRYN_OK && climbed < w->files.all.length; ++climbed)
    {
        litryn_language_file *above = NULL;
        litryn_language_file *holds = NULL;
        if (((*out)->open && (*out)->whole) || !(*out)->path[0])
        {
            break;
        }
        r = main_above(w, *out, &above);
        /* That one's paths start in another folder, and may lead elsewhere. */
        r = r == LITRYN_OK && above ? try_main(w, above, file, &holds) : r;
        if (!holds)
        {
            break;
        }
        *out = holds;
    }
    return r;
}

/* Finds the document each open file is part of, and lets the others go. */
static litryn_result settle(litryn_language_workspace *w)
{
    litryn_result r = LITRYN_OK;
    for (size_t i = 0; r == LITRYN_OK && i < w->files.all.length; ++i)
    {
        /* Files met on the way are added to them. */
        litryn_language_file *file = ((litryn_language_file **)w->files.all.data)[i];
        litryn_language_file *main = NULL;
        litryn_language_project *project;
        r = file->open ? find_main(w, file, &main) : LITRYN_OK;
        r = r == LITRYN_OK && main ? project_of(w, main, &project) : r;
        file->main = main;
    }
    if (r != LITRYN_OK)
    {
        return r;
    }
    litryn_language_project **projects = w->projects.data;
    litryn_language_file *const *files = w->files.all.data;
    size_t kept = 0;
    for (size_t i = 0; i < w->projects.length; ++i)
    {
        const litryn_language_file *main = litryn_language_project_main(projects[i]);
        bool needed = false;
        for (size_t k = 0; !needed && k < w->files.all.length; ++k)
        {
            needed = files[k]->main == main;
        }
        if (needed)
        {
            projects[kept++] = projects[i];
        }
        else
        {
            litryn_language_project_destroy(projects[i]);
        }
    }
    w->projects.length = kept;
    w->unsettled = false;
    return LITRYN_OK;
}

litryn_result litryn_language_workspace_document(litryn_language_workspace *w,
                                                 const litryn_language_file *file,
                                                 litryn_language_project **out, bool *news)
{
    *out = NULL;
    /* Which document a file is part of is found by reading those that may hold it. */
    *news = w->unsettled;
    litryn_result r = w->unsettled ? settle(w) : LITRYN_OK;
    litryn_language_project **projects = w->projects.data;
    for (size_t i = 0; r == LITRYN_OK && i < w->projects.length; ++i)
    {
        *out = litryn_language_project_main(projects[i]) == file->main ? projects[i] : *out;
    }
    const bool stale = *out && litryn_language_project_stale(*out);
    *news = *news || stale;
    return stale ? litryn_language_project_read(*out) : r;
}

litryn_result litryn_language_workspace_go_on(litryn_language_workspace *w,
                                              litryn_language_step *step)
{
    *step = LITRYN_LANGUAGE_NEWS;
    if (w->unsettled)
    {
        return settle(w);
    }
    litryn_language_project **projects = w->projects.data;
    for (size_t i = 0; i < w->projects.length; ++i)
    {
        if (litryn_language_project_stale(projects[i]))
        {
            return litryn_language_project_read(projects[i]);
        }
    }
    for (size_t i = 0; i < w->projects.length; ++i)
    {
        if (litryn_language_project_waiting(projects[i]))
        {
            bool news = false;
            const litryn_result r = litryn_language_project_go_on(projects[i], &news);
            *step = news ? LITRYN_LANGUAGE_NEWS : LITRYN_LANGUAGE_STEP;
            return r;
        }
    }
    *step = LITRYN_LANGUAGE_DONE;
    return LITRYN_OK;
}

litryn_language_file *litryn_language_workspace_loose(litryn_language_workspace *w, size_t *at)
{
    litryn_language_file **files = w->files.all.data;
    for (; *at < w->files.all.length; ++*at)
    {
        litryn_language_file *file = files[*at];
        if (!file->open || file->whole || file->noted || !file->path[0] || file->main != file)
        {
            continue;
        }
        litryn_language_project *const *projects = w->projects.data;
        for (size_t i = 0; i < w->projects.length && !file->noted; ++i)
        {
            file->noted = litryn_language_project_main(projects[i]) == file &&
                          litryn_language_project_undeclared(projects[i]);
        }
        if (file->noted)
        {
            return file;
        }
    }
    return NULL;
}

/* The document a file's problems are told of: its own when it is open, else the first that holds
 * it, by the path of its main file; NULL for none. */
static litryn_language_project *told_of(const litryn_language_workspace *w,
                                        const litryn_language_file *file)
{
    litryn_language_project *found = NULL;
    litryn_language_project *const *projects = w->projects.data;
    for (size_t i = 0; i < w->projects.length; ++i)
    {
        const litryn_language_file *main = litryn_language_project_main(projects[i]);
        if (file->open
                ? main == file->main
                : litryn_language_project_holds(projects[i], file) &&
                      (!found || strcmp(main->path, litryn_language_project_main(found)->path) < 0))
        {
            found = projects[i];
        }
    }
    return found;
}

litryn_result litryn_language_workspace_tell(litryn_language_workspace *w, litryn_line_unit unit,
                                             litryn_language_teller send, void *user)
{
    litryn_vector list = {0};
    litryn_result r = litryn_vector_init(&list, w->allocator, 1, 1);
    for (size_t i = 0; r == LITRYN_OK && i < w->files.all.length; ++i)
    {
        litryn_language_file *file = ((litryn_language_file **)w->files.all.data)[i];
        const litryn_language_project *project = told_of(w, file);
        /* Of one that is not in a document the client was told, it hears that nothing is wrong. */
        if (project ? litryn_language_project_stale(project) : file->open || !file->told.length)
        {
            continue;
        }
        litryn_vector_clear(&list);
        litryn_json_writer writer = {.out = &list, .limit = SIZE_MAX};
        r = project ? litryn_language_project_tell(project, file, unit, &writer)
                    : litryn_json_put(&writer, "[]");
        if (r != LITRYN_OK)
        {
            break;
        }
        const bool none = list.length == 2;
        /* Before its texts are evaluated the client is not told that nothing is wrong. */
        if (none && !file->told.length && project && litryn_language_project_evaluates(project))
        {
            continue;
        }
        const bool same =
            list.length == file->told.length && !memcmp(list.data, file->told.data, list.length);
        if (same && (none || !file->open || file->version == file->told_version))
        {
            continue;
        }
        /* Of a file never spoken of there is nothing to say while nothing is wrong with it. */
        r = none && !file->open && !file->told.length ? LITRYN_OK
                                                      : send(user, file, list.data, list.length);
        litryn_vector_clear(&file->told);
        r = r == LITRYN_OK ? litryn_vector_append(&file->told, list.data, list.length) : r;
        file->told_version = file->version;
    }
    litryn_vector_destroy(&list);
    return r;
}
