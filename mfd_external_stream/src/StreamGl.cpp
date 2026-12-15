#include "StreamGl.h"
#include <cstring>
#include <stdexcept>
#if defined(_WIN32)
namespace mfd::stream::detail
{
namespace
{
PROC LoadGlFunction(const char* name) noexcept
{
    const PROC function = wglGetProcAddress(name);
    // WGL drivers may return these documented failure sentinels instead of nullptr.
    const auto address = reinterpret_cast<std::uintptr_t>(function);
    return address <= 3 || address == UINTPTR_MAX ? nullptr : function;
}
unsigned int ReadGlError() { return glGetError(); }
bool HasInteropExtension()
{
    using GetExtensions = const char*(WINAPI*)(HDC);
    const auto getExtensions = reinterpret_cast<GetExtensions>(LoadGlFunction("wglGetExtensionsStringARB"));
    const char* extensions = getExtensions ? getExtensions(wglGetCurrentDC()) : nullptr;
    if (!extensions) return false;
    constexpr char required[] = "WGL_NV_DX_interop2";
    const char* match = std::strstr(extensions, required);
    return match && (match == extensions || match[-1] == ' ') &&
           (match[sizeof(required) - 1] == ' ' || match[sizeof(required) - 1] == '\0');
}
#if defined(MFD_STREAM_TEST_HOOKS)
RegisterObject testRegistration = nullptr;
LockObjects testLock = nullptr;
unsigned int registrationCalls = 0;
unsigned int lockCalls = 0;
HANDLE WINAPI RejectOpen(void*) { return nullptr; }
HANDLE WINAPI RejectRegistration(HANDLE device, void* object, GLuint name, GLenum type, GLenum access)
{
    // Fail after a successful registration to exercise partial-resource cleanup.
    if (++registrationCalls % 2 == 0) return nullptr;
    return testRegistration(device, object, name, type, access);
}
BOOL WINAPI RejectLock(HANDLE, GLint, HANDLE*) { return FALSE; }
BOOL WINAPI RejectRuntimeLock(HANDLE device, GLint count, HANDLE* objects)
{
    // Three initialization probes and the first displayed frame succeed.
    if (++lockCalls > 4) return FALSE;
    return testLock(device, count, objects);
}
OpenDevice testOpen = nullptr;
CloseDevice testClose = nullptr;
HANDLE firstDevice = nullptr;
bool firstDeviceClosed = false;
HANDLE probedObject = nullptr;
HANDLE WINAPI RecordFirstDevice(void* device)
{
    const HANDLE opened = testOpen(device);
    if (!firstDevice) firstDevice = opened;
    return opened;
}
BOOL WINAPI RecordFirstDeviceClose(HANDLE device)
{
    // A later device may reuse the handle value: once closed, the first device matches no handle.
    if (firstDevice && device == firstDevice) firstDeviceClosed = true;
    return testClose(device);
}
HANDLE WINAPI RecordProbedObject(HANDLE device, void* object, GLuint name, GLenum type, GLenum access)
{
    probedObject = testRegistration(device, object, name, type, access);
    return probedObject;
}
BOOL WINAPI RejectReconfiguredRuntimeLock(HANDLE device, GLint count, HANDLE* objects)
{
    // The first generation keeps working. Later generations pass their initialization probe (the lock
    // that follows each registration) and fail every runtime lock, as in review finding RS-04.
    const bool probe = count == 1 && objects[0] == probedObject;
    probedObject = nullptr;
    const bool first = !firstDeviceClosed && device == firstDevice;
    if (!first && !probe) return FALSE;
    return testLock(device, count, objects);
}
unsigned int completedErrorDrains = 0;
unsigned int faultedErrorDrain = 0;
unsigned int injectedGlError = GL_NO_ERROR;
bool glFaultArmed = false;
/** @brief Makes the given error drain of this process (1-based) report one injected error. */
void ArmGlFault(const unsigned int drain, const unsigned int error) noexcept
{
    if (glFaultArmed) return;
    glFaultArmed = true;
    faultedErrorDrain = drain;
    injectedGlError = error;
}
unsigned int ReadGlErrorWithFault()
{
    const unsigned int error = glGetError();
    if (error != GL_NO_ERROR) return error;
    // Every drain ends on one clean read; the chosen drain gets the injected flag just before it.
    if (faultedErrorDrain != 0 && completedErrorDrains + 1 == faultedErrorDrain)
    {
        faultedErrorDrain = 0;
        return injectedGlError;
    }
    ++completedErrorDrains;
    return error;
}
#endif
} // namespace
GlInterop::GlInterop()
{
    extensionAvailable = HasInteropExtension();
    open = reinterpret_cast<OpenDevice>(LoadGlFunction("wglDXOpenDeviceNV"));
    close = reinterpret_cast<CloseDevice>(LoadGlFunction("wglDXCloseDeviceNV"));
    registerObject = reinterpret_cast<RegisterObject>(LoadGlFunction("wglDXRegisterObjectNV"));
    unregisterObject = reinterpret_cast<UnregisterObject>(LoadGlFunction("wglDXUnregisterObjectNV"));
    lock = reinterpret_cast<LockObjects>(LoadGlFunction("wglDXLockObjectsNV"));
    unlock = reinterpret_cast<LockObjects>(LoadGlFunction("wglDXUnlockObjectsNV"));
    fence = reinterpret_cast<FenceSync>(LoadGlFunction("glFenceSync"));
    wait = reinterpret_cast<ClientWaitSync>(LoadGlFunction("glClientWaitSync"));
    deleteFence = reinterpret_cast<DeleteSync>(LoadGlFunction("glDeleteSync"));
    bindBuffer = reinterpret_cast<BindBuffer>(LoadGlFunction("glBindBuffer"));
    readError = ReadGlError;

#if defined(MFD_STREAM_TEST_HOOKS)
    // Compiled only into the hardware-test library; no production environment switch.
    char mode[32] {};
    GetEnvironmentVariableA("MFD_STREAM_TEST_INTEROP", mode, sizeof(mode));
    // Every "gl-" mode exercises the CPU path, the only one that checks OpenGL errors.
    if (std::strcmp(mode, "cpu") == 0 || std::strncmp(mode, "gl-", 3) == 0) extensionAvailable = false;
    // CPU path drains: 1-2 around texture creation, then 3-4 around the first upload.
    if (std::strcmp(mode, "gl-init-error") == 0) ArmGlFault(2, kGlOutOfMemory);
    if (std::strcmp(mode, "gl-upload-error") == 0) ArmGlFault(4, GL_INVALID_OPERATION);
    if (std::strcmp(mode, "gl-context-lost") == 0) ArmGlFault(3, kGlContextLost);
    if (glFaultArmed) readError = ReadGlErrorWithFault;
    if (std::strcmp(mode, "open") == 0) open = RejectOpen;
    if (std::strcmp(mode, "register") == 0)
    { testRegistration = registerObject; registerObject = RejectRegistration; }
    if (std::strcmp(mode, "lock") == 0) lock = RejectLock;
    if (std::strcmp(mode, "runtime-lock") == 0)
    { testLock = lock; lock = RejectRuntimeLock; }
    if (std::strcmp(mode, "reconfigure-lock") == 0)
    {
        testOpen = open; open = RecordFirstDevice;
        testClose = close; close = RecordFirstDeviceClose;
        testRegistration = registerObject; registerObject = RecordProbedObject;
        testLock = lock; lock = RejectReconfiguredRuntimeLock;
    }
    if (std::strcmp(mode, "unsupported") == 0)
    { extensionAvailable = false; bindBuffer = nullptr; }
#endif
}
bool GlInterop::Available() const noexcept
{
    return extensionAvailable && open && close && registerObject && unregisterObject &&
           lock && unlock && SyncAvailable();
}
bool GlInterop::SyncAvailable() const noexcept { return fence && wait && deleteFence; }
GlTexture::~GlTexture() { Reset(); }
void GlTexture::Create()
{
    glGenTextures(1, &name_);
    if (!name_) throw std::runtime_error("Cannot allocate external stream OpenGL texture");
}
void GlTexture::Reset() noexcept
{
    if (name_) glDeleteTextures(1, &name_);
    name_ = 0;
}
} // namespace mfd::stream::detail
#endif
