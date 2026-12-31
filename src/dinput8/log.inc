static void Log(const char* fmt, ...) {
    if (!g_logEnabled) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    OutputDebugStringA(buf);
    // Log file next to the exe (dlc_dll_log.txt). The handle stays open and is flushed on a
    // timer: opening and closing per line cost frame rate when several lines are written per frame.
    FILE*& f = g_logFile;
    static uint64_t lastFlush = 0;
    if (!f) {
        f = fopen("dlc_dll_log.txt", "a");
        if (f) setvbuf(f, nullptr, _IOFBF, 1 << 16);
    }
    if (f) {
        fputs(buf, f);
        fputc('\n', f);
        const uint64_t now = GetTickCount64();
        if (g_logFlushNow || now - lastFlush > 250) { lastFlush = now; fflush(f); }
    }
}

// Lines written just before a crash would otherwise sit in the buffer. Probes call
// LogFlushNow(), and a vectored handler flushes on every first-chance access violation.
static void LogFlushNow() {
    if (g_logFile) fflush(g_logFile);
}
static LONG CALLBACK LogFlushOnAccessViolation(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord && ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && g_logFile) {
        static volatile LONG lastTick = 0;
        const LONG now = static_cast<LONG>(GetTickCount());
        if (now - lastTick > 50) { lastTick = now; fflush(g_logFile); }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

// One zeroed 128-byte descriptor per class. The registrar also writes +0x60 itself.
static uint8_t g_descriptors[64][128];   // room for up to 64 classes; we only use 29

// DLCWorldComponent (0xB98B6142) Deserialize, slot 2. Port of PS3 sub_AB9728:
//   1. parent WorldComponent::Deserialize (PC sub_935400): one 4-byte World uid
//   2. u32 count
//   3. count x DLCAddon (0x14F43DD7) uid
// Without a real slot 2 the object reads zero bytes and the stream desyncs into the next
// record, which re-enters World::Deserialize and crashes the DLCWorld load.
static const uintptr_t ADDR_SUB_935400 = EXE(0x00935400);   // PC WorldComponent::Deserialize

static int g_dlcwcCount = 0;
