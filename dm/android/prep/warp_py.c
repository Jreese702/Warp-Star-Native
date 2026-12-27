// Python for Prepare (warp_prep.py), as a program of its own: libwarp_py.so in the app's library folder, the one place an app may start programs from.
// lz4's decoder (dm/third_party/lz4) is linked in and exported for nso.py, which reaches it through ctypes.
#include <Python.h>
#include "lz4.h"
__attribute__((used, visibility("default"))) void *warp_lz4 = (void *)LZ4_decompress_safe;
int main(int c, char **v) { return Py_BytesMain(c, v); }
