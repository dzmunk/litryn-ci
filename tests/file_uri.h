/* The URI of a file on this machine. */
#ifndef LITRYN_TEST_FILE_URI_H
#define LITRYN_TEST_FILE_URI_H

/* What stands before a whole path in its URI: a Windows path begins with a drive and no slash. */
#ifdef _WIN32
#define FILE_URI "file:///"
#else
#define FILE_URI "file://"
#endif

#endif
