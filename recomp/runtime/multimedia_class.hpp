// Windows: a thread's place in the multimedia scheduler's classes ("Pro Audio", "Games"), so that it
// isn't held back behind background work. avrt.dll is asked for as the game runs, from the system's
// folder only, not linked: linked, a system without it won't start the program at all, where the class
// is a help the game can go without. Include after <windows.h>.
#pragma once

#if defined(_WIN32)

namespace qilin::rt {

template <class F>
F system_function(const wchar_t* library, const char* name) {
    const HMODULE module = LoadLibraryExW(library, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return module ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(module, name))) : nullptr;
}

// Null where there is no such service: no change.
inline HANDLE join_multimedia_class(const wchar_t* task) {
    using Join = HANDLE(WINAPI*)(LPCWSTR, LPDWORD);
    static const Join join = system_function<Join>(L"avrt.dll", "AvSetMmThreadCharacteristicsW");
    DWORD index = 0;
    return join ? join(task, &index) : nullptr;
}
inline void leave_multimedia_class(HANDLE joined) {
    using Leave = BOOL(WINAPI*)(HANDLE);
    static const Leave leave = system_function<Leave>(L"avrt.dll", "AvRevertMmThreadCharacteristics");
    if (joined && leave) leave(joined);
}

}  // namespace qilin::rt

#endif
