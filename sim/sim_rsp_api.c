/* sim_rsp_api.c: the RSP2 through the SDRplay API v3 (see sim_rsp.h).
 *
 * The API is SDRplay's own download (the library, its headers and the sdrplay_apiService);
 * none of it is in this repository. It is compiled in only where its headers are found
 * (sim/Makefile: SIM_RSP_API), and the library is loaded at run time with dlopen(), so a
 * simulator built here still starts on a computer without it. */
#include "sim_rsp.h"
#include <stdio.h>
#include <string.h>

#if SIM_RSP_API
#include <dlfcn.h>
#include <stdlib.h>
#include <sdrplay_api.h>

static struct {
    void *lib;
    sdrplay_api_Open_t Open;
    sdrplay_api_Close_t Close;
    sdrplay_api_ApiVersion_t ApiVersion;
    sdrplay_api_LockDeviceApi_t LockDeviceApi;
    sdrplay_api_UnlockDeviceApi_t UnlockDeviceApi;
    sdrplay_api_GetDevices_t GetDevices;
    sdrplay_api_SelectDevice_t SelectDevice;
    sdrplay_api_ReleaseDevice_t ReleaseDevice;
    sdrplay_api_GetErrorString_t GetErrorString;
    sdrplay_api_GetDeviceParams_t GetDeviceParams;
    sdrplay_api_Init_t Init;
    sdrplay_api_Uninit_t Uninit;
    sdrplay_api_Update_t Update;
} A;

typedef struct {
    sdrplay_api_DeviceT dev;
    sdrplay_api_DeviceParamsT *p;
    sim_rsp_t *core;
    bool inited, opened;
} rsp_dev_t;

static bool load(char *err, size_t errlen)
{
    if (A.lib) return true;
    static const char *const names[] = { "libsdrplay_api.so.3", "/usr/local/lib/libsdrplay_api.so.3", "libsdrplay_api.so",
                                         "/usr/local/lib/libsdrplay_api.so" };
    for (size_t i = 0; i < sizeof names / sizeof names[0] && !A.lib; ++i) A.lib = dlopen(names[i], RTLD_NOW);
    if (!A.lib) { snprintf(err, errlen, "the SDRplay API library is not installed (libsdrplay_api.so.3)"); return false; }
#define SYM(n) if (!(*(void **)&A.n = dlsym(A.lib, "sdrplay_api_" #n))) { snprintf(err, errlen, "the SDRplay API has no sdrplay_api_" #n); dlclose(A.lib); A.lib = NULL; return false; }
    SYM(Open) SYM(Close) SYM(ApiVersion) SYM(LockDeviceApi) SYM(UnlockDeviceApi) SYM(GetDevices) SYM(SelectDevice)
    SYM(ReleaseDevice) SYM(GetErrorString) SYM(GetDeviceParams) SYM(Init) SYM(Uninit) SYM(Update)
#undef SYM
    return true;
}

/* the API's stream thread */
static void stream_a(short *xi, short *xq, sdrplay_api_StreamCbParamsT *params, unsigned int n, unsigned int reset, void *ctx)
{
    (void)reset;
    rsp_dev_t *d = ctx;
    if (d->core) sim_rsp_feed(d->core, xi, xq, n, params->rfChanged != 0);
}
static void stream_b(short *xi, short *xq, sdrplay_api_StreamCbParamsT *params, unsigned int n, unsigned int reset, void *ctx)
{
    (void)xi; (void)xq; (void)params; (void)n; (void)reset; (void)ctx;
}
static void event(sdrplay_api_EventT id, sdrplay_api_TunerSelectT tuner, sdrplay_api_EventParamsT *params, void *ctx)
{
    rsp_dev_t *d = ctx;
    if (!d->core) return;
    if (id == sdrplay_api_PowerOverloadChange) {
        sim_rsp_event_overload(d->core, params->powerOverloadParams.powerOverloadChangeType == sdrplay_api_Overload_Detected);
        /* the API wants each overload message acknowledged (its specification and examples) */
        A.Update(d->dev.dev, tuner, sdrplay_api_Update_Ctrl_OverloadMsgAck, sdrplay_api_Update_Ext1_None);
    } else if (id == sdrplay_api_DeviceRemoved) sim_rsp_event_removed(d->core);
}

static bool set_freq(void *ctx, uint32_t hz)
{
    rsp_dev_t *d = ctx;
    d->p->rxChannelA->tunerParams.rfFreq.rfHz = (double)hz;
    return A.Update(d->dev.dev, d->dev.tuner, sdrplay_api_Update_Tuner_Frf, sdrplay_api_Update_Ext1_None) == sdrplay_api_Success;
}
static bool set_gain(void *ctx, int grdb, int lna)
{
    rsp_dev_t *d = ctx;
    d->p->rxChannelA->tunerParams.gain.gRdB = grdb;
    d->p->rxChannelA->tunerParams.gain.LNAstate = (unsigned char)lna;
    if (!d->inited) return true;                     /* Init() sends it */
    return A.Update(d->dev.dev, d->dev.tuner, sdrplay_api_Update_Tuner_Gr, sdrplay_api_Update_Ext1_None) == sdrplay_api_Success;
}
static void dev_close(void *ctx)
{
    rsp_dev_t *d = ctx;
    if (d->inited) A.Uninit(d->dev.dev);
    if (d->opened) { A.ReleaseDevice(&d->dev); A.Close(); }
    free(d);
}
static const sim_rsp_ops_t OPS = { set_freq, set_gain, dev_close };

sim_rsp_t *sim_rsp_open(const char *serial, sim_rsp_ant_t ant, uint32_t lo_hz, char *err, size_t errlen)
{
    if (!load(err, errlen)) return NULL;
    sdrplay_api_ErrT e = A.Open();
    if (e != sdrplay_api_Success) { snprintf(err, errlen, "SDRplay API: %s (is the sdrplay_apiService running?)", A.GetErrorString(e)); return NULL; }
    float ver = 0;
    if (A.ApiVersion(&ver) != sdrplay_api_Success || ver < 3.0f) { snprintf(err, errlen, "SDRplay API %.2f: version 3 needed", (double)ver); A.Close(); return NULL; }
    rsp_dev_t *d = calloc(1, sizeof *d);
    if (!d) { A.Close(); snprintf(err, errlen, "out of memory"); return NULL; }
    d->opened = true;
    sdrplay_api_DeviceT devs[SDRPLAY_MAX_DEVICES]; unsigned int nd = 0;
    A.LockDeviceApi();
    A.GetDevices(devs, &nd, SDRPLAY_MAX_DEVICES);
    int pick = -1;
    for (unsigned int i = 0; i < nd && pick < 0; ++i)
        if (devs[i].hwVer == SDRPLAY_RSP2_ID && (!serial || !strcmp(serial, devs[i].SerNo))) pick = (int)i;
    if (pick < 0) {
        A.UnlockDeviceApi(); A.Close(); free(d);
        if (serial) snprintf(err, errlen, "no RSP2 with serial %s (%u SDRplay devices free)", serial, nd);
        else snprintf(err, errlen, "no free RSP2 (%u SDRplay devices free; is another program using it?)", nd);
        return NULL;
    }
    d->dev = devs[pick];
    e = A.SelectDevice(&d->dev);
    A.UnlockDeviceApi();
    if (e != sdrplay_api_Success) { snprintf(err, errlen, "RSP2 %s: %s", d->dev.SerNo, A.GetErrorString(e)); A.Close(); free(d); return NULL; }
    if (A.GetDeviceParams(d->dev.dev, &d->p) != sdrplay_api_Success || !d->p->rxChannelA) {
        snprintf(err, errlen, "RSP2 %s: no device parameters", d->dev.SerNo); d->opened = true; dev_close(d); return NULL;
    }
    /* 2.56 MS/s zero IF, 200 kHz filter, the API's decimation by 16: 160 kHz, the radio's I/Q rate */
    d->p->devParams->fsFreq.fsHz = 16.0 * SIM_RSP_FS;
    sdrplay_api_RxChannelParamsT *ch = d->p->rxChannelA;
    ch->tunerParams.bwType = sdrplay_api_BW_0_200;
    ch->tunerParams.ifType = sdrplay_api_IF_Zero;
    ch->tunerParams.rfFreq.rfHz = (double)lo_hz;
    ch->ctrlParams.decimation.enable = 1;
    ch->ctrlParams.decimation.decimationFactor = 16;
    ch->ctrlParams.decimation.wideBandSignal = 0;
    ch->ctrlParams.agc.enable = sdrplay_api_AGC_DISABLE;       /* the firmware's own gain control drives it */
    ch->ctrlParams.dcOffset.DCenable = 1;
    ch->ctrlParams.dcOffset.IQenable = 1;
    ch->rsp2TunerParams.antennaSel = ant == SIM_RSP_ANT_B ? sdrplay_api_Rsp2_ANTENNA_B : sdrplay_api_Rsp2_ANTENNA_A;
    ch->rsp2TunerParams.amPortSel = ant == SIM_RSP_ANT_HIZ ? sdrplay_api_Rsp2_AMPORT_1 : sdrplay_api_Rsp2_AMPORT_2;
    ch->rsp2TunerParams.biasTEnable = 0;
    ch->rsp2TunerParams.rfNotchEnable = 0;
    ch->tunerParams.gain.gRdB = 40;
    ch->tunerParams.gain.LNAstate = 0;
    d->core = sim_rsp_core(&OPS, d, ant, lo_hz);
    if (!d->core) { dev_close(d); snprintf(err, errlen, "out of memory"); return NULL; }
    sdrplay_api_CallbackFnsT cb = { stream_a, stream_b, event };
    e = A.Init(d->dev.dev, &cb, d);
    if (e != sdrplay_api_Success) {
        snprintf(err, errlen, "RSP2 %s: start failed: %s", d->dev.SerNo, A.GetErrorString(e));
        sim_rsp_close(d->core);                      /* closes d too */
        return NULL;
    }
    d->inited = true;
    printf("RSP2: serial %s, antenna %s, %u kHz I/Q (API %.2f)\n", d->dev.SerNo,
           ant == SIM_RSP_ANT_B ? "B" : ant == SIM_RSP_ANT_HIZ ? "Hi-Z" : "A", SIM_RSP_FS / 1000u, (double)ver);
    return d->core;
}

#else   /* built without the SDRplay API's headers */

sim_rsp_t *sim_rsp_open(const char *serial, sim_rsp_ant_t ant, uint32_t lo_hz, char *err, size_t errlen)
{
    (void)serial; (void)ant; (void)lo_hz;
    snprintf(err, errlen, "this simulator was built without the SDRplay API (install it, then make sim again)");
    return NULL;
}

#endif
