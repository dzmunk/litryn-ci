#ifndef LITRYN_INSPECTION_ABI_H
#define LITRYN_INSPECTION_ABI_H

/* The inspection reader's interface version, its one source: the reader returns it
 * (litryn_inspection_abi_version), its assets record it as "abi" (cmake/InspectionAbi.cmake reads
 * this line), the page's geometry adapter is built with it (EditorHost.cmake), and the editor's
 * build and server read it here and refuse a reader recording another. Raise it with any change
 * to the reader's exported functions or their meaning. */
#define LITRYN_INSPECTION_ABI 14

#endif
