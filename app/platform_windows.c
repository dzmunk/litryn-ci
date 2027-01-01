#include "platform.h"
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* A UTF-8 path or text as a wide string over the system allocator: NULL (errno set) when it is not
 * UTF-8 or cannot be held. Release it with wide_release. */
static wchar_t *wide(const char *text, size_t *size)
{
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, NULL, 0);
    if (length <= 0)
    {
        errno = EINVAL;
        return NULL;
    }
    *size = (size_t)length * sizeof(wchar_t);
    wchar_t *out = NULL;
    if (litryn_allocate(litryn_allocator_system(), *size, _Alignof(wchar_t), (void **)&out) !=
        LITRYN_OK)
    {
        errno = ENOMEM;
        return NULL;
    }
    (void)MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, out, length);
    return out;
}

static void wide_release(wchar_t *text, size_t size)
{
    litryn_deallocate(litryn_allocator_system(), text, size, _Alignof(wchar_t));
}

/* A UTF-8 path as a wide one, as wide() makes it; one whose whole path (from the current
 * directory) is as long as a directory's may not be (MAX_PATH less 12) made whole and given the
 * \\?\ prefix, which lifts the system's limit on its length. */
static wchar_t *wide_path(const char *path, size_t *size)
{
    wchar_t *name = wide(path, size);
    /* The length with its terminator; 0 for a name the system cannot make whole, left to fail
     * where it is used. */
    const DWORD length = name ? GetFullPathNameW(name, 0, NULL, NULL) : 0;
    if (length < MAX_PATH - 12)
    {
        return name;
    }
    wchar_t *whole = NULL;
    const size_t whole_size = ((size_t)length + 8) * sizeof(wchar_t);
    if (litryn_allocate(litryn_allocator_system(), whole_size, _Alignof(wchar_t),
                        (void **)&whole) != LITRYN_OK)
    {
        wide_release(name, *size);
        errno = ENOMEM;
        return NULL;
    }
    /* Room for "\\?\UNC\" before it, which takes the place of a network path's "\\". */
    wchar_t *const full = whole + 7;
    const DWORD written = GetFullPathNameW(name, length, full, NULL);
    wide_release(name, *size);
    if (!written || written >= length)
    {
        litryn_deallocate(litryn_allocator_system(), whole, whole_size, _Alignof(wchar_t));
        errno = EINVAL;
        return NULL;
    }
    static const wchar_t local[] = L"\\\\?\\";
    static const wchar_t network[] = L"\\\\?\\UNC";
    wchar_t *start = full;
    if (!wcsncmp(full, local, 4) || !wcsncmp(full, L"\\\\.\\", 4))
    {
        /* Already so, or a device's. */
    }
    else if (full[0] == L'\\' && full[1] == L'\\')
    {
        start = full + 1 - 7;
        memcpy(start, network, 7 * sizeof(wchar_t));
    }
    else
    {
        start = full - 4;
        memcpy(start, local, 4 * sizeof(wchar_t));
    }
    if (start != whole)
    {
        memmove(whole, start, (wcslen(start) + 1) * sizeof(wchar_t));
    }
    *size = whole_size;
    return whole;
}

/* A wide string as UTF-8 over `allocator`: NULL when it cannot be held. */
static char *narrow(litryn_allocator allocator, const wchar_t *text, size_t *size)
{
    const int length = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    if (length <= 0)
    {
        return NULL;
    }
    char *out = NULL;
    if (litryn_allocate(allocator, (size_t)length, 1, (void **)&out) != LITRYN_OK)
    {
        return NULL;
    }
    (void)WideCharToMultiByte(CP_UTF8, 0, text, -1, out, length, NULL, NULL);
    *size = (size_t)length;
    return out;
}

/* errno for the calling thread's last Windows error. */
static void set_errno(void)
{
    switch (GetLastError())
    {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND:
        case ERROR_INVALID_NAME:
        case ERROR_BAD_NETPATH:
            errno = ENOENT;
            break;
        case ERROR_ACCESS_DENIED:
        case ERROR_SHARING_VIOLATION:
        case ERROR_LOCK_VIOLATION:
            errno = EACCES;
            break;
        case ERROR_FILE_EXISTS:
        case ERROR_ALREADY_EXISTS:
            errno = EEXIST;
            break;
        case ERROR_NOT_ENOUGH_MEMORY:
        case ERROR_OUTOFMEMORY:
            errno = ENOMEM;
            break;
        case ERROR_DISK_FULL:
        case ERROR_HANDLE_DISK_FULL:
            errno = ENOSPC;
            break;
        default:
            errno = EIO;
            break;
    }
}

/* Seconds and nanoseconds since 1970 from a FILETIME's 100 ns since 1601. */
static void unix_time(FILETIME t, int64_t *seconds, uint32_t *nanoseconds)
{
    const uint64_t ticks = (uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime;
    const int64_t since_1601 = (int64_t)(ticks / 10000000u);
    *seconds = since_1601 - INT64_C(11644473600);
    *nanoseconds = (uint32_t)(ticks % 10000000u) * 100u;
}

/* `link`: the handle is a reparse point itself, a symbolic link or a junction. */
static litryn_platform_status converted(const BY_HANDLE_FILE_INFORMATION *info, bool link)
{
    litryn_platform_status out = {
        .volume = info->dwVolumeSerialNumber,
        .file = (uint64_t)info->nFileIndexHigh << 32 | info->nFileIndexLow,
        .size = (uint64_t)info->nFileSizeHigh << 32 | info->nFileSizeLow,
        .kind = link                                                ? LITRYN_PLATFORM_LINK
                : info->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? LITRYN_PLATFORM_DIRECTORY
                : info->dwFileAttributes & FILE_ATTRIBUTE_DEVICE    ? LITRYN_PLATFORM_OTHER
                                                                    : LITRYN_PLATFORM_REGULAR};
    unix_time(info->ftLastWriteTime, &out.modified_seconds, &out.modified_nanoseconds);
    return out;
}

/* A handle to `path` for reading its attributes (or its bytes), shared with every other opener. */
static HANDLE open_handle(const char *path, DWORD access, DWORD flags)
{
    size_t size;
    wchar_t *name = wide_path(path, &size);
    if (!name)
    {
        return INVALID_HANDLE_VALUE;
    }
    const HANDLE h =
        CreateFileW(name, access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | flags, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        set_errno();
    }
    wide_release(name, size);
    return h;
}

static bool status_through(const char *path, DWORD flags, litryn_platform_status *out)
{
    const HANDLE h = open_handle(path, FILE_READ_ATTRIBUTES, flags);
    if (h == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info;
    const bool known = GetFileInformationByHandle(h, &info) != 0;
    /* Opened as itself, a reparse point is a link only when it redirects to another path: a
     * cloud file's placeholder, say, is an ordinary file. */
    FILE_ATTRIBUTE_TAG_INFO tag = {0};
    const bool link =
        known && (flags & FILE_FLAG_OPEN_REPARSE_POINT) &&
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
        GetFileInformationByHandleEx(h, FileAttributeTagInfo, &tag, sizeof(tag)) &&
        (tag.ReparseTag == IO_REPARSE_TAG_SYMLINK || tag.ReparseTag == IO_REPARSE_TAG_MOUNT_POINT);
    if (!known)
    {
        set_errno();
    }
    (void)CloseHandle(h);
    if (known)
    {
        *out = converted(&info, link);
    }
    return known;
}

bool litryn_platform_status_of(const char *path, litryn_platform_status *out)
{
    return status_through(path, 0, out);
}

bool litryn_platform_link_status(const char *path, litryn_platform_status *out)
{
    return status_through(path, FILE_FLAG_OPEN_REPARSE_POINT, out);
}

litryn_result litryn_platform_read_file(litryn_allocator allocator, const char *path, size_t limit,
                                        litryn_vector *out, litryn_platform_status *status)
{
    const HANDLE h = open_handle(path, GENERIC_READ, 0);
    if (h == INVALID_HANDLE_VALUE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    BY_HANDLE_FILE_INFORMATION info;
    litryn_result s = LITRYN_OK;
    litryn_vector v = {0};
    litryn_platform_status st = {0};
    if (!GetFileInformationByHandle(h, &info))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    else
    {
        st = converted(&info, false);
        if (st.kind != LITRYN_PLATFORM_REGULAR || st.size > limit || st.size > SIZE_MAX)
        {
            s = LITRYN_ERROR_LIMIT;
        }
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_init(&v, allocator, 1, 1);
    }
    if (s == LITRYN_OK)
    {
        s = litryn_vector_reserve(&v, (size_t)st.size);
    }
    while (s == LITRYN_OK && v.length < (size_t)st.size)
    {
        const size_t left = (size_t)st.size - v.length;
        DWORD n = 0;
        if (!ReadFile(h, (unsigned char *)v.data + v.length,
                      left > 0x40000000u ? 0x40000000u : (DWORD)left, &n, NULL) ||
            !n)
        {
            s = LITRYN_ERROR_INVALID_ARGUMENT;
            break;
        }
        v.length += n;
    }
    unsigned char extra;
    DWORD more = 0;
    if (s == LITRYN_OK && (!ReadFile(h, &extra, 1, &more, NULL) || more))
    {
        s = LITRYN_ERROR_INVALID_ARGUMENT;
    }
    (void)CloseHandle(h);
    if (s != LITRYN_OK)
    {
        litryn_vector_destroy(&v);
        return s;
    }
    *out = v;
    if (status)
    {
        *status = st;
    }
    return LITRYN_OK;
}

FILE *litryn_platform_open(const char *path, const char *mode)
{
    size_t path_size;
    size_t mode_size;
    wchar_t *name = wide_path(path, &path_size);
    if (!name)
    {
        return NULL;
    }
    wchar_t *how = wide(mode, &mode_size);
    FILE *file = how ? _wfopen(name, how) : NULL;
    if (how)
    {
        wide_release(how, mode_size);
    }
    wide_release(name, path_size);
    return file;
}

/* Writes all of `bytes` to `h`. */
static bool write_all(HANDLE h, const unsigned char *bytes, size_t length)
{
    while (length)
    {
        DWORD n = 0;
        if (!WriteFile(h, bytes, length > 0x40000000u ? 0x40000000u : (DWORD)length, &n, NULL) ||
            !n)
        {
            set_errno();
            return false;
        }
        bytes += n;
        length -= n;
    }
    return true;
}

bool litryn_platform_replace_file(const char *path, const void *bytes, size_t length,
                                  const litryn_platform_status *keep,
                                  const litryn_platform_expected *expected)
{
    size_t size;
    wchar_t *target = wide_path(path, &size);
    if (!target)
    {
        return false;
    }
    /* "PATH.tmp.NNNNNNNN", a name no other writer holds: created only where none is. */
    const size_t target_length = wcslen(target);
    const size_t temporary_size = (target_length + 16) * sizeof(wchar_t);
    wchar_t *temporary = NULL;
    if (litryn_allocate(litryn_allocator_system(), temporary_size, _Alignof(wchar_t),
                        (void **)&temporary) != LITRYN_OK)
    {
        wide_release(target, size);
        errno = ENOMEM;
        return false;
    }
    HANDLE h = INVALID_HANDLE_VALUE;
    const DWORD process = GetCurrentProcessId();
    for (DWORD attempt = 0; h == INVALID_HANDLE_VALUE && attempt < 1000; ++attempt)
    {
        const DWORD n = process * 1000u + attempt + GetTickCount();
        memcpy(temporary, target, target_length * sizeof(wchar_t));
        static const wchar_t digits[] = L"0123456789abcdef";
        wchar_t *at = temporary + target_length;
        static const wchar_t tmp[] = L".tmp.";
        memcpy(at, tmp, 5 * sizeof(wchar_t));
        at += 5;
        for (int shift = 28; shift >= 0; shift -= 4)
        {
            *at++ = digits[(n >> shift) & 15u];
        }
        *at = 0;
        h = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (h == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_EXISTS)
        {
            break;
        }
    }
    bool ok = h != INVALID_HANDLE_VALUE;
    if (!ok)
    {
        set_errno();
    }
    else
    {
        ok = write_all(h, bytes, length);
        if (ok && !FlushFileBuffers(h))
        {
            set_errno();
            ok = false;
        }
        if (!CloseHandle(h))
        {
            ok = false;
        }
        litryn_platform_status now;
        if (ok && keep && litryn_platform_status_of(path, &now) &&
            litryn_platform_same_file(keep, &now))
        {
            ok = false;
        }
        if (ok && expected)
        {
            ok = litryn_platform_matches(path, expected);
        }
        if (ok && !(expected ? ReplaceFileW(target, temporary, NULL, 0, NULL, NULL)
                             : MoveFileExW(temporary, target,
                                           MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)))
        {
            set_errno();
            ok = false;
        }
        if (!ok)
        {
            const int error = errno;
            (void)DeleteFileW(temporary);
            errno = error;
        }
    }
    litryn_deallocate(litryn_allocator_system(), temporary, temporary_size, _Alignof(wchar_t));
    wide_release(target, size);
    return ok;
}

bool litryn_platform_proof_path(litryn_allocator allocator, litryn_vector *path)
{
    wchar_t root[MAX_PATH + 1];
    const DWORD n = GetTempPathW(MAX_PATH + 1, root);
    size_t size = 0;
    char *temp = n && n <= MAX_PATH ? narrow(allocator, root, &size) : NULL;
    if (!temp)
    {
        return false;
    }
    litryn_vector v = {0};
    const bool ready = litryn_vector_init(&v, allocator, 1, 1) == LITRYN_OK &&
                       litryn_vector_append(&v, temp, size - 1) == LITRYN_OK &&
                       litryn_vector_reserve(&v, size + 64) == LITRYN_OK;
    litryn_deallocate(allocator, temp, size, 1);
    for (DWORD i = 0; ready && i < 1000; ++i)
    {
        const int length = snprintf((char *)v.data + v.length, 64, "litryn-%lu-%lu",
                                    GetCurrentProcessId(), GetTickCount() + i);
        size_t bytes;
        wchar_t *dir = length > 0 && length < 48 ? wide_path(v.data, &bytes) : NULL;
        if (!dir)
        {
            break;
        }
        const bool made = CreateDirectoryW(dir, NULL) != 0;
        const DWORD error = GetLastError();
        wide_release(dir, bytes);
        if (made)
        {
            static const char name[] = "\\review.pdf";
            v.length += (size_t)length;
            memcpy((char *)v.data + v.length, name, sizeof(name));
            v.length += sizeof(name);
            *path = v;
            return true;
        }
        if (error != ERROR_ALREADY_EXISTS)
        {
            break;
        }
    }
    litryn_vector_destroy(&v);
    return false;
}

void litryn_platform_proof_release(litryn_vector *path, const char *comparison)
{
    if (path->length)
    {
        size_t size;
        wchar_t *text = comparison ? wide_path(comparison, &size) : NULL;
        if (text)
        {
            (void)DeleteFileW(text);
            wide_release(text, size);
        }
        wchar_t *name = wide_path(path->data, &size);
        if (name)
        {
            (void)DeleteFileW(name);
            wchar_t *at = wcsrchr(name, L'\\');
            if (at)
            {
                *at = 0;
                (void)RemoveDirectoryW(name);
            }
            wide_release(name, size);
        }
        litryn_vector_destroy(path);
    }
}

/* CreateProcessW's default search includes the current directory. Use only absolute
 * directories on PATH, so a program next to the writer's file cannot be selected. */
static bool viewer(litryn_vector *name)
{
    static const wchar_t leaf[] = L"\\pdftoppm.exe";
    for (const wchar_t *dir = _wgetenv(L"PATH"); dir && *dir;)
    {
        const size_t n = wcscspn(dir, L";");
        const bool quoted = n >= 2 && dir[0] == L'"' && dir[n - 1] == L'"';
        const wchar_t *p = dir + quoted;
        const size_t length = quoted ? n - 2 : n;
        if (length >= 3 &&
            ((p[1] == L':' && (p[2] == L'\\' || p[2] == L'/')) || (p[0] == L'\\' && p[1] == L'\\')))
        {
            name->length = 0;
            if (litryn_vector_append(name, p, length) != LITRYN_OK ||
                litryn_vector_append(name, leaf, sizeof(leaf) / sizeof(*leaf)) != LITRYN_OK)
            {
                return false;
            }
            const DWORD flags = GetFileAttributesW(name->data);
            if (flags != INVALID_FILE_ATTRIBUTES && !(flags & FILE_ATTRIBUTE_DIRECTORY))
            {
                return true;
            }
        }
        dir += n + (dir[n] != 0);
    }
    return false;
}

/* Drain the pipe while the process runs. Waiting for exit first can leave the writer
 * blocked on a full pipe. */
static bool collect_page(HANDLE process, HANDLE pipe, litryn_vector *png)
{
    const DWORD start = GetTickCount();
    unsigned char bytes[16384];
    bool ended = false;
    for (;;)
    {
        const DWORD elapsed = GetTickCount() - start;
        if (elapsed >= LITRYN_PROOF_TIMEOUT_MS)
        {
            return false;
        }
        DWORD ready = 0;
        if (!PeekNamedPipe(pipe, NULL, 0, NULL, &ready, NULL))
        {
            if (GetLastError() != ERROR_BROKEN_PIPE ||
                WaitForSingleObject(process, LITRYN_PROOF_TIMEOUT_MS - elapsed) != WAIT_OBJECT_0)
            {
                return false;
            }
            break;
        }
        if (ready)
        {
            DWORD n = 0;
            const DWORD take = ready < sizeof(bytes) ? ready : (DWORD)sizeof(bytes);
            if (!ReadFile(pipe, bytes, take, &n, NULL) || !n ||
                n > LITRYN_PROOF_PNG_LIMIT - png->length ||
                litryn_vector_append(png, bytes, n) != LITRYN_OK)
            {
                return false;
            }
        }
        else if (ended)
        {
            break;
        }
        else
        {
            ended = WaitForSingleObject(process, 2) == WAIT_OBJECT_0;
        }
    }
    DWORD status = 0;
    return GetExitCodeProcess(process, &status) && status == 0;
}

bool litryn_platform_proof_page(const char *pdf, size_t page, litryn_vector *png)
{
    litryn_vector program = {0};
    const HANDLE input = open_handle(pdf, GENERIC_READ, FILE_FLAG_OPEN_REPARSE_POINT);
    if (input == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof(inherit), .bInheritHandle = TRUE};
    const HANDLE quiet = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     &inherit, OPEN_EXISTING, 0, NULL);
    HANDLE read_end = NULL;
    HANDLE write_end = NULL;
    PROCESS_INFORMATION process = {0};
    bool started = false;
    if (quiet != INVALID_HANDLE_VALUE &&
        litryn_vector_init(&program, png->allocator, sizeof(wchar_t), _Alignof(wchar_t)) ==
            LITRYN_OK &&
        viewer(&program) && SetHandleInformation(input, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) &&
        CreatePipe(&read_end, &write_end, &inherit, 65536) &&
        SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0))
    {
        wchar_t line[160];
        const int n = swprintf(line, 160, L"pdftoppm -png -singlefile -scale-to %d -f %zu -l %zu -",
                               LITRYN_PROOF_EDGE, page, page);
        STARTUPINFOW start = {.cb = sizeof(start),
                              .dwFlags = STARTF_USESTDHANDLES,
                              .hStdInput = input,
                              .hStdOutput = write_end,
                              .hStdError = quiet};
        started = n > 0 && n < 160 &&
                  CreateProcessW(program.data, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL,
                                 &start, &process);
    }
    litryn_vector_destroy(&program);
    (void)CloseHandle(input);
    if (quiet != INVALID_HANDLE_VALUE)
    {
        (void)CloseHandle(quiet);
    }
    if (write_end)
    {
        (void)CloseHandle(write_end);
    }
    const bool ok = started && collect_page(process.hProcess, read_end, png);
    if (started)
    {
        if (!ok && WaitForSingleObject(process.hProcess, 0) == WAIT_TIMEOUT)
        {
            (void)TerminateProcess(process.hProcess, 1);
            (void)WaitForSingleObject(process.hProcess, INFINITE);
        }
        (void)CloseHandle(process.hThread);
        (void)CloseHandle(process.hProcess);
    }
    if (read_end)
    {
        (void)CloseHandle(read_end);
    }
    return ok;
}

bool litryn_platform_make_directory(const char *path)
{
    size_t size;
    wchar_t *name = wide_path(path, &size);
    if (!name)
    {
        return false;
    }
    bool made = CreateDirectoryW(name, NULL) != 0;
    if (!made)
    {
        made = GetLastError() == ERROR_ALREADY_EXISTS;
        set_errno();
    }
    wide_release(name, size);
    return made;
}

litryn_result litryn_platform_program(litryn_allocator allocator, litryn_vector *out)
{
    const litryn_allocator system = litryn_allocator_system();
    litryn_result r = litryn_vector_init(out, allocator, 1, 1);
    /* A name longer than its room fills it. */
    bool whole = false;
    for (DWORD room = MAX_PATH; r == LITRYN_OK && !whole; room *= 2)
    {
        wchar_t *file = NULL;
        const size_t size = room * sizeof(wchar_t);
        r = litryn_allocate(system, size, _Alignof(wchar_t), (void **)&file);
        const DWORD length = r == LITRYN_OK ? GetModuleFileNameW(NULL, file, room) : 0;
        whole = length < room;
        size_t bytes = 0;
        char *name = length && whole ? narrow(system, file, &bytes) : NULL;
        if (name)
        {
            r = litryn_vector_append(out, name, bytes);
            litryn_deallocate(system, name, bytes, 1);
        }
        if (file)
        {
            wide_release(file, size);
        }
    }
    return r;
}

litryn_result litryn_platform_list_directory(litryn_allocator allocator, const char *path,
                                             litryn_vector *out)
{
    const size_t path_length = strlen(path);
    if (path_length > SIZE_MAX - 3)
    {
        return LITRYN_ERROR_OVERFLOW;
    }
    char *pattern = NULL;
    if (litryn_allocate(allocator, path_length + 3, 1, (void **)&pattern) != LITRYN_OK)
    {
        return LITRYN_ERROR_OUT_OF_MEMORY;
    }
    memcpy(pattern, path, path_length);
    memcpy(pattern + path_length, "/*", 3);
    size_t size;
    wchar_t *name = wide_path(pattern, &size);
    litryn_deallocate(allocator, pattern, path_length + 3, 1);
    if (!name)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    WIN32_FIND_DATAW found;
    const HANDLE search = FindFirstFileW(name, &found);
    wide_release(name, size);
    if (search == INVALID_HANDLE_VALUE)
    {
        return LITRYN_ERROR_INVALID_ARGUMENT;
    }
    litryn_vector names = {0};
    litryn_result r = litryn_vector_init(&names, allocator, 1, 1);
    for (bool more = true; r == LITRYN_OK && more; more = FindNextFileW(search, &found) != 0)
    {
        if (!wcscmp(found.cFileName, L".") || !wcscmp(found.cFileName, L".."))
        {
            continue;
        }
        size_t entry_size;
        char *entry = narrow(allocator, found.cFileName, &entry_size);
        r = entry ? litryn_platform_name_insert(&names, entry, entry_size - 1)
                  : LITRYN_ERROR_OUT_OF_MEMORY;
        if (entry)
        {
            litryn_deallocate(allocator, entry, entry_size, 1);
        }
    }
    (void)FindClose(search);
    if (r != LITRYN_OK)
    {
        litryn_vector_destroy(&names);
        return r;
    }
    *out = names;
    return LITRYN_OK;
}

void litryn_platform_pause(unsigned milliseconds)
{
    Sleep(milliseconds);
}

void litryn_platform_wait_for_change(const char *const *paths, size_t count, unsigned milliseconds)
{
    /* One notification for each directory holding a watched file, as many as one wait takes. */
    HANDLE changes[MAXIMUM_WAIT_OBJECTS];
    DWORD held = 0;
    for (size_t i = 0; i < count && held < MAXIMUM_WAIT_OBJECTS; ++i)
    {
        const char *const separator = litryn_platform_last_separator(paths[i]);
        const size_t length = separator ? (size_t)(separator - paths[i]) + 1 : 1;
        char *directory = NULL;
        if (litryn_allocate(litryn_allocator_system(), length + 1, 1, (void **)&directory) !=
            LITRYN_OK)
        {
            continue;
        }
        if (separator)
        {
            memcpy(directory, paths[i], length);
        }
        else
        {
            directory[0] = '.';
        }
        directory[length] = 0;
        size_t size;
        wchar_t *name = wide_path(directory, &size);
        litryn_deallocate(litryn_allocator_system(), directory, length + 1, 1);
        if (!name)
        {
            continue;
        }
        const HANDLE h = FindFirstChangeNotificationW(
            name, FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE |
                FILE_NOTIFY_CHANGE_LAST_WRITE);
        wide_release(name, size);
        if (h != INVALID_HANDLE_VALUE)
        {
            changes[held++] = h;
        }
    }
    if (held)
    {
        (void)WaitForMultipleObjects(held, changes, FALSE, milliseconds);
    }
    else
    {
        Sleep(milliseconds);
    }
    for (DWORD i = 0; i < held; ++i)
    {
        (void)FindCloseChangeNotification(changes[i]);
    }
}

void litryn_platform_binary_streams(void)
{
    (void)_setmode(_fileno(stdin), _O_BINARY);
    (void)_setmode(_fileno(stdout), _O_BINARY);
    (void)_setmode(_fileno(stderr), _O_BINARY);
}

char **litryn_platform_arguments(int argc, char **argv)
{
    (void)argv;
    int count = 0;
    wchar_t **wide_arguments = CommandLineToArgvW(GetCommandLineW(), &count);
    if (!wide_arguments || count != argc || count < 0)
    {
        if (wide_arguments)
        {
            (void)LocalFree(wide_arguments);
        }
        return NULL;
    }
    char **out = NULL;
    const litryn_allocator system = litryn_allocator_system();
    bool held = litryn_allocate(system, ((size_t)count + 1) * sizeof(char *), _Alignof(char *),
                                (void **)&out) == LITRYN_OK;
    for (int i = 0; held && i < count; ++i)
    {
        size_t size;
        out[i] = narrow(system, wide_arguments[i], &size);
        held = out[i] != NULL;
    }
    (void)LocalFree(wide_arguments);
    if (!held)
    {
        return NULL; /* The process ends at once, which gives back what was held. */
    }
    out[count] = NULL;
    return out;
}

int litryn_platform_input_waiting(unsigned milliseconds)
{
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    if (input == INVALID_HANDLE_VALUE || !input)
    {
        return -1;
    }
    if (GetFileType(input) != FILE_TYPE_PIPE)
    {
        const DWORD waited = WaitForSingleObject(input, milliseconds);
        return waited == WAIT_OBJECT_0 ? 1 : waited == WAIT_TIMEOUT ? 0 : -1;
    }
    /* A pipe signals no wait: its bytes are looked at, a few milliseconds apart. */
    for (unsigned waited = 0;; waited += 10)
    {
        DWORD available = 0;
        if (!PeekNamedPipe(input, NULL, 0, NULL, &available, NULL))
        {
            return GetLastError() == ERROR_BROKEN_PIPE ? 1 : -1;
        }
        if (available)
        {
            return 1;
        }
        if (waited >= milliseconds)
        {
            return 0;
        }
        Sleep(10);
    }
}

/* Appends `text` to the command line at *at as one argument CommandLineToArgvW reads back
 * whole: quoted, with each quote and the backslashes before it or before the closing quote
 * doubled. */
static void quoted_argument(wchar_t *line, size_t *at, const wchar_t *text)
{
    line[(*at)++] = L'"';
    for (const wchar_t *p = text;; ++p)
    {
        size_t backslashes = 0;
        while (*p == L'\\')
        {
            ++p;
            ++backslashes;
        }
        const size_t copies = !*p          ? backslashes * 2
                              : *p == L'"' ? backslashes * 2 + 1
                                           : backslashes;
        for (size_t i = 0; i < copies; ++i)
        {
            line[(*at)++] = L'\\';
        }
        if (!*p)
        {
            break;
        }
        line[(*at)++] = *p;
    }
    line[(*at)++] = L'"';
}

int litryn_platform_shell(const char *command)
{
    size_t size;
    wchar_t *text = wide(command, &size);
    if (!text)
    {
        return -1;
    }
    /* "sh -c "COMMAND"": the quoted command at most doubles, with its quotes. */
    const size_t length = wcslen(text);
    const size_t line_size = (length * 2 + 16) * sizeof(wchar_t);
    wchar_t *line = NULL;
    if (length > SIZE_MAX / 8 || litryn_allocate(litryn_allocator_system(), line_size,
                                                 _Alignof(wchar_t), (void **)&line) != LITRYN_OK)
    {
        wide_release(text, size);
        return -1;
    }
    static const wchar_t shell[] = L"sh -c ";
    memcpy(line, shell, sizeof(shell) - sizeof(wchar_t));
    size_t at = sizeof(shell) / sizeof(wchar_t) - 1;
    quoted_argument(line, &at, text);
    line[at] = 0;
    wide_release(text, size);
    /* Its standard streams are the caller's, as system() gives them. */
    (void)fflush(NULL);
    STARTUPINFOW start = {.cb = sizeof(start)};
    PROCESS_INFORMATION process;
    const BOOL started =
        CreateProcessW(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &start, &process);
    litryn_deallocate(litryn_allocator_system(), line, line_size, _Alignof(wchar_t));
    if (!started)
    {
        return -1;
    }
    DWORD status = 0;
    const bool ended = WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0 &&
                       GetExitCodeProcess(process.hProcess, &status);
    (void)CloseHandle(process.hThread);
    (void)CloseHandle(process.hProcess);
    return ended && status <= INT32_MAX ? (int)status : -1;
}

/* User and kernel time in 100 ns units from a pair of FILETIMEs. */
static uint64_t cpu_time(FILETIME kernel, FILETIME user)
{
    return ((uint64_t)kernel.dwHighDateTime << 32 | kernel.dwLowDateTime) +
           ((uint64_t)user.dwHighDateTime << 32 | user.dwLowDateTime);
}

clock_t litryn_platform_thread_clock(void)
{
    FILETIME created;
    FILETIME ended;
    FILETIME kernel;
    FILETIME user;
    if (!GetThreadTimes(GetCurrentThread(), &created, &ended, &kernel, &user))
    {
        return (clock_t)-1;
    }
    /* clock_t is a 32-bit long here: a thread's 24 days of CPU time are past it. */
    const uint64_t ticks = cpu_time(kernel, user) / (10000000u / CLOCKS_PER_SEC);
    return ticks >= LONG_MAX ? (clock_t)-1 : (clock_t)ticks;
}

bool litryn_platform_memory_available(uint64_t *out)
{
    MEMORYSTATUSEX memory = {.dwLength = sizeof(memory)};
    if (!GlobalMemoryStatusEx(&memory))
    {
        return false;
    }
    *out = memory.ullAvailPhys;
    return true;
}

uint32_t litryn_platform_today(void)
{
    SYSTEMTIME local;
    GetLocalTime(&local);
    return (uint32_t)local.wYear * 10000u + (uint32_t)local.wMonth * 100u + (uint32_t)local.wDay;
}
