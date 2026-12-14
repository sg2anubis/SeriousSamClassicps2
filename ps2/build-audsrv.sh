#!/bin/bash
# Build a private copy of PS2SDK audsrv. Original library and system SDK stay untouched.
set -eu
: "${PS2SDKSRC:?set PS2SDKSRC to the PS2SDK source tree}"
dest=$(realpath "$1")
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cp -r "$PS2SDKSRC/iop/sound/audsrv/"{Makefile,include,src} "$tmp/"
cd "$tmp"
sed -i '/adpcm = alloc_new_sample();/a\        if (!adpcm) { sbuffer[0] = -AUDSRV_ERR_OUT_OF_MEMORY; return sbuffer; }' src/adpcm.c
sed -i '/^I_sceSdGetAddr$/a I_sceSdGetParam' src/imports.lst
cat >> src/adpcm.c <<'EOF'

// One EE transaction per mix. Each slot owns one CORE1 channel.
// A zero id stops a slot. The EE changes the serial for each retrigger.
int ssps2_mix(unsigned *data, int size)
{
    static unsigned serial[8];
    unsigned on = 0, off = 0, sounding = 0;
    int i;
    if (size != 128) return -1;
    for (i=0; i<8; i++) {
        unsigned *v = data + 4*i;
        unsigned ch = SD_CORE_1 | ((i+1)<<1);
        unsigned mask = 1u << (i+1);
        if (serial[i] && sceSdGetParam(ch | SD_VPARAM_ENVX)) sounding |= 1u << i;
        if (!v[0]) {
            if (serial[i]) {
                off |= mask;
                sceSdSetParam(ch | SD_VPARAM_VOLL, 0);
                sceSdSetParam(ch | SD_VPARAM_VOLR, 0);
            }
            serial[i]=0;
            continue;
        }
        if (v[1] != serial[i]) {
            adpcm_list_t *sample = adpcm_loaded(v[0]);
            if (!sample) return -2;
            sceSdSetAddr(ch | SD_VOICE_START, sample->spu2_addr);
            serial[i] = v[1];
            on |= mask;
        }
        sceSdSetParam(ch | SD_VPARAM_PITCH, v[2] & 0x3fff);
        sceSdSetParam(ch | SD_VPARAM_VOLL, v[3] & 0x3fff);
        sceSdSetParam(ch | SD_VPARAM_VOLR, (v[3]>>16) & 0x3fff);
    }
    if (off) sceSdSetSwitch(SD_CORE_1 | SD_SWITCH_KOFF, off);
    if (on) sceSdSetSwitch(SD_CORE_1 | SD_SWITCH_KON, on);
    data[1] = sounding;
    return 0x190;
}
EOF
sed -i '/^static void \*rpc_command/i extern int ssps2_mix(unsigned *, int);' src/rpc_server.c
sed -i '/case AUDSRV_INIT:/i\        case 0x190: ret = ssps2_mix(data, size); break;' src/rpc_server.c
make -j4
cp irx/*.irx "$dest"
