// Makes one deliberate bad access; the guarded heap must end the process.
#include <windows.h>

#include <string>

int main(int argc, char** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    const std::string fault = argc > 1 ? argv[1] : "none";
    char* const block = new char[21];
    volatile char* const view = block;
    view[20] = 1;
    if (fault == "read-past") return view[21] == 0 ? 0 : 0;
    if (fault == "write-past") view[21] = 1;
    delete[] block;
    if (fault == "after-free") return view[0] == 0 ? 0 : 0;
    if (fault == "double-free") operator delete[](const_cast<char*>(view));
    return 0;
}
