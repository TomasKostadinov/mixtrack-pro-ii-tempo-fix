#ifndef MIXTRACK_LOOPBACK
#define MIXTRACK_LOOPBACK
// COM ABI published in microsoft/MIDI, WindowsMidiServices.idl,
// Midi2MidiSrvTransport.idl, Midi2LoopbackMidiTransport.idl.
// Service session only. Does not write any system MIDI configuration.
#include <objbase.h>
typedef struct SrvTransport SrvTransport;
typedef struct SrvConfig SrvConfig;
#define BASE_COM(T)                                                                                \
    HRESULT(STDMETHODCALLTYPE *query)(T *, REFIID, void **);                                       \
    ULONG(STDMETHODCALLTYPE *addRef)(T *);                                                         \
    ULONG(STDMETHODCALLTYPE *release)(T *)
typedef struct {
    BASE_COM(SrvTransport);
    HRESULT(STDMETHODCALLTYPE *activate)(SrvTransport *, REFIID, void **);
} TransportMethods;
typedef struct {
    BASE_COM(SrvConfig);
    HRESULT(STDMETHODCALLTYPE *initialize)(SrvConfig *, GUID, void *, void *);
    HRESULT(STDMETHODCALLTYPE *update)(SrvConfig *, LPCWSTR, LPWSTR *);
    HRESULT(STDMETHODCALLTYPE *shutdown)(SrvConfig *);
} ConfigMethods;
#undef BASE_COM
struct SrvTransport {
    const TransportMethods *api;
};
struct SrvConfig {
    const ConfigMethods *api;
};
static const GUID clsMidiSrv = {
    0x2ba15e4e, 0x5417, 0x4a66, {0x85, 0xb8, 0x2b, 0x22, 0x60, 0xef, 0xbc, 0x84}};
static const GUID iidTransport = {
    0xea264200, 0x3328, 0x49e5, {0x88, 0x15, 0x73, 0x64, 0x9a, 0x87, 0x48, 0xbe}};
static const GUID iidManager = {
    0xf19dd642, 0x1809, 0x4497, {0x9e, 0xee, 0xf2, 0x30, 0xb1, 0x1b, 0xd6, 0xfb}};
static const GUID clsLoop = {
    0x942bf02d, 0x93c0, 0x4ea8, {0xb0, 0x3e, 0xd5, 0x11, 0x56, 0xca, 0x75, 0xe1}};
static const WCHAR loopRequest[] =
    L"{\"endpointTransportPluginSettings\":{\"{942BF02D-93C0-4EA8-B03E-D51156CA75E1}\":{"
    L"\"create\":{\"{BACEFECC-BF88-428D-8B96-BA5639214F54}\":{"
    L"\"endpointA\":{\"name\":\"Fader Send\",\"description\":\"Mixtrack Fader Fix "
    L"A\",\"uniqueIdentifier\":\"MT2FADERBACEFECC\"},"
    L"\"endpointB\":{\"name\":\"Fader Return\",\"description\":\"Mixtrack Fader Fix "
    L"B\",\"uniqueIdentifier\":\"MT2FADERBACEFECC\"}"
    L"}}}}}";
static DWORD WINAPI provisionLoop(void *unused) {
    (void)unused;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (FAILED(hr))
        return (DWORD)hr;
    SrvTransport *srv = NULL;
    SrvConfig *cfg = NULL;
    LPWSTR answer = NULL;
    hr = CoCreateInstance(&clsMidiSrv, NULL, CLSCTX_INPROC_SERVER, &iidTransport, (void **)&srv);
    if (SUCCEEDED(hr) && srv) {
        hr = srv->api->activate(srv, &iidManager, (void **)&cfg);
        if (SUCCEEDED(hr) && cfg) {
            hr = cfg->api->initialize(cfg, clsLoop, NULL, NULL);
            if (SUCCEEDED(hr)) {
                hr = cfg->api->update(cfg, loopRequest, &answer);
                if (SUCCEEDED(hr) && answer && wcsstr(answer, L"\"success\":false"))
                    hr = E_FAIL;
                cfg->api->shutdown(cfg);
            }
            cfg->api->release(cfg);
        }
        srv->api->release(srv);
    }
    CoTaskMemFree(answer);
    CoUninitialize();
    return (DWORD)hr;
}
#endif
