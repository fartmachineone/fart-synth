#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
"""Python ports of the non-compiler parts of sdk/Build.ps1, for
tools/build-firmware-linux.sh.

  preflight ROOT TOOLCHAIN      manifest, toolchain, synth.json and version checks
  sources ROOT                  application sources in Build.ps1's order
  identity ROOT                 build identity (hex) as Build.ps1 computes it
  check ROOT BUILD NMFILE       Test-Firmware: symbols, SRAM, heap, ELF sections
  ram BUILD NMFILE [BASELINE]   RAM/image summary from the link map, optionally vs a baseline build
  fits BUILD                    exit 1 with a clear message if the app image exceeds the FM1 layout
  unpack FWSC OUTDIR            decode a .fwsc into flash.bin, ota.bin, app.bin

Each check raises with Build.ps1's own message, so a failure here reads the
same as it would on Windows.
"""
import hashlib, json, os, re, struct, sys

def sha(path):
    with open(path, 'rb') as f:
        return hashlib.sha256(f.read()).hexdigest()

def fail(message):
    sys.exit('fm1fw: ' + message)

def win_key(path):
    # Sort-Object FullName on Windows: case-insensitive, punctuation before
    # digits before letters. For FM1's ASCII names this equals ordinal
    # case-insensitive order; checked against the published V14 build id.
    return [((2 if c.isalpha() else 1 if c.isdigit() else 0), ord(c)) for c in path.lower()]

def app_files(root):
    out = []
    for d, _, files in os.walk(os.path.join(root, 'app')):
        for f in files:
            out.append(os.path.relpath(os.path.join(d, f), root).replace(os.sep, '/'))
    return sorted(out, key=lambda p: win_key(p.replace('/', '\\')))

def sources(root):
    return [p for p in app_files(root)
            if os.path.splitext(p)[1] in ('.c', '.S') and not p.startswith('app/synth/')]

def identity(root):
    inputs = ['dx7', sha(os.path.join(root, 'sdk/manifest.json'))]
    inputs += [p + ':' + sha(os.path.join(root, p)) for p in app_files(root)]
    return hashlib.sha256('\n'.join(inputs).encode('utf-8')).hexdigest()

def load_json(path):
    with open(path, encoding='utf-8-sig') as f:
        return json.load(f)

def preflight(root, toolchain):
    sdk = os.path.join(root, 'sdk')
    version = open(os.path.join(root, 'app/version.h'), encoding='utf-8').read()
    m = re.search(r'(?m)^#define FM1_RELEASE_VERSION "(V(?:0[1-9]|[1-9][0-9]{1,2}))"\s*$', version)
    if not m: fail('Set FM1_RELEASE_VERSION in app/version.h.')
    release = m.group(1)
    m = re.search(r'(?m)^#define FM1_UPDATE_PRODUCT "(FM-1_8[0-9]{6})"\s*$', version)
    if not m: fail('Set a compatible FM1_UPDATE_PRODUCT in app/version.h.')
    product = m.group(1)
    if not os.path.isfile(os.path.join(toolchain, 'bin/clang.exe')):
        fail('Install JieLi Windows toolchain 2.5.3 and set FM1_PI32_TOOLCHAIN to its pi32 directory.')
    manifest = load_json(os.path.join(sdk, 'manifest.json'))
    if manifest.get('abi') != 131072: fail('This application requires the matching 128-frame SDK.')
    ext = manifest.get('external_toolchain')
    if ext:
        if ext.get('schema') != 1 or not ext.get('files'): fail('Invalid external toolchain manifest.')
        for req in ('bin/clang.exe', 'bin/pi32v2-ld.exe', 'bin/LLVMgold.dll', 'bin/llvm-nm.exe', 'bin/llvm-objcopy.exe'):
            if req not in ext['files']: fail('Missing toolchain contract: ' + req)
        for name, digest in ext['files'].items():
            if not re.fullmatch(r'(bin|lib)/[A-Za-z0-9_./-]+', name) or '..' in name.split('/') or not re.fullmatch(r'[a-f0-9]{64}', digest):
                fail('Invalid external toolchain entry.')
            path = os.path.join(toolchain, name)
            if not os.path.isfile(path) or sha(path) != digest:
                fail('External toolchain does not match the SDK: %s (%s)' % (name, ext.get('name')))
    synth = load_json(os.path.join(sdk, 'synth.json'))
    if (synth.get('schema') != 4 or synth.get('api') != 8 or synth.get('kernel_abi') != 3 or
            synth.get('block_frames') != 128 or synth.get('sample_rate') != 44100 or
            synth.get('sdk_block_sha256') != sha(os.path.join(sdk, 'include/fm1_block.h')) or
            synth.get('native_sha256') != sha(os.path.join(sdk, 'lib/libfm1_engine.a'))):
        fail('Native DSP kernels and SDK audio contracts do not match. Install a matching SDK package.')
    if not re.search(r'(?m)^#define FM1_DSP_ABI 3U\s*$', open(os.path.join(root, 'app/synth/engine.h'), encoding='utf-8').read()):
        fail('Unsupported native DSP ABI.')
    for name, digest in (synth.get('portable_contracts') or {}).items():
        if not re.fullmatch(r'[A-Za-z0-9_]+\.inc', name) or digest != sha(os.path.join(root, 'app/synth', name)):
            fail('Fixed DSP coefficients differ from the native kernels.')
    if not synth.get('sram_required') or not synth.get('sram_optional'): fail('Native DSP SRAM contract is missing.')
    for name in synth['sram_required'] + synth['sram_optional']:
        if not re.fullmatch(r'[A-Za-z_][\w.$]*', name): fail('Invalid DSP SRAM symbol.')
    for name, digest in manifest['files'].items():
        full = os.path.realpath(os.path.join(root, name))
        if not full.startswith(os.path.realpath(sdk) + os.sep) or sha(full) != digest:
            fail('SDK payload changed: ' + name)
    for d, _, files in os.walk(sdk):
        for f in files:
            rel = os.path.relpath(os.path.join(d, f), root).replace(os.sep, '/')
            if rel != 'sdk/manifest.json' and rel not in manifest['files']:
                fail('Unexpected SDK file: ' + rel)
    print('release=%s product=%s' % (release, product))

def parse_nm(path):
    info = {}
    heap = {}
    usb_midi = False
    pat = re.compile(r'^([0-9a-fA-F]+)[ \t]+(([0-9a-fA-F]+)[ \t]+)?([A-Za-z])[ \t]+([^\r]+)')
    with open(path, encoding='utf-8', errors='replace') as f:
        for line in f:
            m = pat.match(line.rstrip('\n'))
            if not m: continue
            name = m.group(5)
            entry = {'address': int(m.group(1), 16), 'size': int(m.group(3), 16) if m.group(3) else None, 'kind': m.group(4)}
            info[name] = entry
            if re.match(r'(__fat_|fat_sdfile_fat_ops$|jl_fat_vfs_ops$|nor_sdfile_vfs_ops$|sdfile_ext_vfs_ops$)', name):
                fail('Unused filesystem entered the fixed Flash runtime: ' + name)
            if 'HEAP' in name or ('heap' in name and entry['kind'] == 'A'): heap[name] = entry['address']
            if name.startswith('lv_'): fail('Unexpected LVGL runtime: ' + name)
            if re.search(r'usb.*midi|midi.*usb', name): usb_midi = True
    return info, heap, usb_midi

EXTRA = ['groove_sequence_render','groove_sequence_clock','groove_sequence_position','groove_sequence_transport','fm1_sea_decode_groups','fm1_codec_sea_mono_s16_run']
EXTRA_TAIL = ['synth_dx7_render','synth_dx7_midi','synth_dx7_key','fm1_dx7_panic','fm_exp2_fixed','bass303_bank_render','bass303_bank_key','bass303_bank_set','drum808_kit_render','drum808_kit_trigger','psg_render','psg_key','psg_midi','psg_panic','psg_set','psg_get','pluck_render','pluck_key','pluck_midi','pluck_panic','pluck_set','pluck_get','fm1_mix128','fm1_mix_mono_stereo128','fm1_bus_output128','fm1_master_mix128','fm1_master_gain','fm1_declick128','fm1_render_begin','fm1_render_end','synth_dx7_active','bass303_bank_active','drum808_kit_active','psg_active','pluck_active','sampledrum_active','synth_dx7_limit','psg_limit','pluck_limit','sampledrum_limit','bass303_advance_idle','fm1_send128','fm1_fx_render','fm1_fx_clear','fm1_fx_active','sampledrum_render','sampledrum_trigger','sampledrum_panic','psg_active_chips']

def in_sram(entry):
    return 0x01c00000 <= entry['address'] < 0x01c80000

def check(root, build, nmfile, extra_sram=()):
    sdk = os.path.join(root, 'sdk')
    elf = os.path.join(build, 'sdk.elf')
    report = os.path.join(build, 'firmware-report.json')
    open(report, 'w').write('{"passed":false}')
    synth = load_json(os.path.join(sdk, 'synth.json'))
    extra = EXTRA + synth['sram_required'] + EXTRA_TAIL + list(extra_sram)
    info, heap, usb_midi = parse_nm(nmfile)
    regs = [('initcall',4,4),('early_initcall',16,4),('late_initcall',4,4),('platform_initcall',4,4),('module_initcall',4,4),
            ('sys_event_handler',12,12),('syscfg_ops',84,28),('lp_target',72,8),('sys_cpu_timer',16,16),
            ('clock_critical_handler',16,8),('vfs_ops',120,120),('audio_decoder',56,56),('audio_hwaccel',32,32)]
    for name, minimum, stride in regs:
        b, e = '_%s_begin' % name, '_%s_end' % name
        if b not in info or e not in info: b, e = '%s_begin' % name, '%s_end' % name
        if b not in info or e not in info: fail('Runtime registration range missing: ' + name)
        size = info[e]['address'] - info[b]['address']
        if size < minimum or size % stride: fail('Runtime registration table invalid: ' + name)
        if name == 'vfs_ops' and size != 120: fail('Expected only the internal Flash filesystem registration.')
    required = ['fm1_r_7919135c9963','fm1_r_1f449c2c7b8f','vSoftwareInterruptISR','fm1_r_e7d3da61dac2','fm1_r_1993f9b103e3','fm1_r_05431712fb7b',
        'fm1_update_init','fm1_update_message','fm1_update_busy','fm1_build_id','fm1_flash_init',
        'sdfile_vfs_ops','sdfile_init','syscfg_vm_init','syscfg_btif_init',
        'wifi_get_xosc','wifi_get_mcs_dgain','wifi_get_pa_trim_data',
        'connectivity_wl82_bluetooth_start','ble_profile_init','att_server_init',
        'fm1_ble_set_role','fm1_ble_scan','fm1_ble_connect','fm1_ble_disconnect','fm1_ble_get_status','fm1_ble_get_device',
        'audio_app_usb_microphone_enable','audio_app_usb_speaker_enable',
        'connectivity_audio_usb_microphone_enable','connectivity_audio_usb_speaker_enable',
        'audio_app_bluetooth_open','sbc_decoder','sbc_hwaccel','avdtp_packet_handler','bt_get_local_name','bt_get_mac_addr',
        'fm1_bluetooth_configure','fm1_bluetooth_get_status',
        'groove_tuning_capture','groove_tuning_apply','groove_project_apply_edit']
    for name in required:
        if name not in info: fail('Required runtime symbol absent: ' + name)
    for name in ('sdp_send_cmd_iotl','sdp_master_packet_handler','gatt_client_discover_primary_services_by_uuid128'):
        if name not in info or info[name]['kind'] not in 'TtNn' or not info[name]['size'] or info[name]['size'] <= 16:
            fail('Bluetooth discovery implementation missing or stubbed: ' + name)
    for name in ('fm1_r_dee1ea411566','fm1_r_d16405f329ed','fm1_r_f03cc16d330d','fm1_r_1993f9b103e3',
                 'fm1_io_trs_midi_enabled','fm1_r_05431712fb7b','fm1_r_0aa010fe1de1','fm1_r_33d5e5b63b6b','fm1_app_sysex'):
        if name not in info or info[name]['kind'] not in 'TNtn' or not info[name]['size']:
            fail('Application callback was lost or replaced by a weak default: ' + name)
    # The list above misses some (fm1_app_midi_received: MIDI in would be dead
    # with no other sign). Any function app/ defines must be the one linked,
    # unless app/ marks its own as weak.
    app = '\n'.join(open(os.path.join(root, p), encoding='utf-8', errors='replace').read() for p in app_files(root) if p.endswith(('.c', '.inc')))
    for name, entry in info.items():
        if entry['kind'] in 'WwVv' and re.search(r'^(?!.*\b(?:extern|weak)\b)\w[\w \t*()"]*\b%s\s*\([^;{]*\)\s*\{' % re.escape(name), app, re.M):
            fail('A function of app/ lost to a weak default: ' + name)
    if info['fm1_build_id']['size'] != 32: fail('Browser update build identity must be exactly 32 bytes.')
    if info.get('fm1_update_identity', {}).get('size') != 27: fail('FM1 update identity must be exactly 27 bytes.')
    if not usb_midi: fail('USB MIDI runtime is missing.')
    for name in ('CurrentTCB','highCurrentTCB','xIdleTaskHandle'):
        if name not in info or info[name]['size'] != 4: fail('Platform RTOS ABI is invalid: ' + name)
    for name in ('__rt_local_irq_disable','__rt_local_irq_enable','bt_lock_cnt',
        'fm1_r_83b2de623a96','fm1_r_c327ea18da09','cpuSuspend','audio_app_worker','edr_name','ble_name',
        'a2dp_source_event_handler','a2dp_source_sbc_codec','hfp_profile_init','hfp_ag_profile_init',
        'spp_user_send_data','avrcp_player_event','hid_diy_regiest_callback','obex_connection_req',
        'pan_cmd_io_ctrl','gatt_client_discover_primary_services','ancs_client_init','ams_client_init',
        'sdio_host_init','wl30_sdio_claim_irq','wl30_sdio_release_irq','wifi_on','wifi_off',
        'wifi_rx_task','wifi_tx_task','ui_yuv420_to_rgb565_pairs','ui_tiny_ttf_pack_scanline'):
        if name in info: fail('Unsupported platform runtime entered FM1: ' + name)
    mapping = open(os.path.join(build, 'sdk.map'), encoding='utf-8', errors='replace').read()
    if 'sdk/lib/libfm1_engine.a(' not in mapping: fail('Fixed native SDK archive missing.')
    if 'libfm1_runtime.a(' in mapping: fail('Only the fixed music/BLE SDK may be linked.')
    for item in ('/system.a(','audio_server.a(','media_app.a(','btstack.a(','lib_ui.a(','libjpeg_decode_only.a('):
        if item in mapping: fail('Unsupported FM1 link input: ' + item)
    for member in ('a2dp_source','ams_client','ancs_client','avctp','avrcp','bip','bnep','bt_audio',
        'client_user','hfp_ag_profile','hfp_profile','hid','iap_profile','obex','opp','pan',
        'pbg_profile','rfcomm','spp_profile','spp_update_profile','spp_user','vCard'):
        if '.a(%s.c.o)' % member in mapping: fail('Unsupported FM1 link member: ' + member)
    acl = {}
    for d in ('tx', 'rx'):
        b = 'acl_%s_pool' % d; e = b + '_end'
        if b not in info or e not in info: fail('Required controller pool missing: ' + b)
        acl[d] = info[e]['address'] - info[b]['address']
    if acl['tx'] < 1024 or acl['rx'] < 4096: fail('Classic ACL pools too small; need 1024/4096 bytes.')
    m = re.search(r'0x([0-9a-fA-F]+)[^\r\n]*_MALLOC_SIZE[ ]*=', mapping)
    if not m: fail('Cannot find runtime heap in link map.')
    heap_bytes = int(m.group(1), 16)
    if heap_bytes < 49152: fail('FM1 runtime heap is %d bytes; need at least 49152.' % heap_bytes)
    callbacks = ['fm1_r_e7d3da61dac2','fm1_r_1993f9b103e3','fm1_r_05431712fb7b','fm1_r_ffe3f82683f6','fm1_audio_irq','fm1_flash_worker_prepare',
        'fm1_r_7e12ed19990d','fm1_r_74310ca1fed9',
        'fm1_engine_render','fm1_engine_output_level','fm1_audio_copy','fm1_output_mix',
        'fm1_usb_audio_read','fm1_bluetooth_audio_read','fm1_usb_audio_write','connectivity_audio_get_speaker_volume','connectivity_audio_get_mic_volume'] + extra
    for name in synth['sram_optional'] + synth.get('native_sram_optional', []):
        if name in info: callbacks.append(name)
    callbacks += ['cpu_enter_sfc_critical','cpu_exit_sfc_critical','enter_spi_code','exit_spi_code','fm1_r_da3931a5b7a8','sfc_drop_cache']
    for name in ('audio_app_usb_mix','audio_app_usb_record','audio_app_usb_replace_input',
        'render_stereo','effects_render','effects_sample','sequence_event','clock_publish',
        'groove_arp_event','groove_arp_running','engine_note'):
        if name in info: callbacks.append(name)
    engine_ready = 'fm1_r_0aa010fe1de1' in info and info['fm1_r_0aa010fe1de1']['address'] > 0
    if engine_ready:
        callbacks.append('fm1_r_0aa010fe1de1')
        if 'fm1_r_33d5e5b63b6b' in info and info['fm1_r_33d5e5b63b6b']['address'] > 0: callbacks.append('fm1_r_33d5e5b63b6b')
    for name in callbacks:
        if name not in info: fail('Audio callback absent: ' + name)
        if not in_sram(info[name]): fail('Audio callback is outside internal SRAM: ' + name)
    for name in ('fm1_input_tick','fm1_panel_irq','fm1_scan_decode','fm1_key_pin','fm1_encoder_pin','fm1_quadrature'):
        if name not in info or not in_sram(info[name]):
            fail('Panel scan code or wiring table is outside internal SRAM: ' + name)
    data = open(elf, 'rb').read()
    def rng(off, n):
        if off < 0 or n < 0 or off > len(data) or n > len(data) - off: fail('Truncated ELF.')
    def u16(off): rng(off, 2); return struct.unpack_from('<H', data, off)[0]
    def u32(off): rng(off, 4); return struct.unpack_from('<I', data, off)[0]
    rng(0, 52)
    if list(data[0:6]) != [127, 69, 76, 70, 1, 1]: fail('Expected ELF32 little endian.')
    entry = u32(24)
    if (entry != 0x02000120 or '_start' not in info or info['_start']['address'] != entry or
            '_text_rodata_begin' not in info or info['_text_rodata_begin']['address'] != entry):
        fail('Firmware startup must match the fixed ROM entry and the first packaged instruction.')
    table, stride, count, stri = u32(32), u16(46), u16(48), u16(50)
    if stride < 40 or not count or stri >= count: fail('Invalid ELF section table.')
    rng(table, stride * count)
    sh = table + stri * stride
    soff, sbytes = u32(sh + 16), u32(sh + 20)
    rng(soff, sbytes)
    sections = []; payload = 0; app_image = 0
    for i in range(count):
        h = table + i * stride
        noff, typ, flags, addr, off, size = u32(h), u32(h + 4), u32(h + 8), u32(h + 12), u32(h + 16), u32(h + 20)
        if typ != 8: rng(off, size)
        if not (flags & 2) or not size: continue
        if noff >= sbytes: fail('ELF section name is outside string table.')
        start = soff + noff; end = start
        while end < soff + sbytes and data[end]: end += 1
        if end >= soff + sbytes: fail('Unterminated ELF section name.')
        name = data[start:end].decode('ascii')
        if not re.fullmatch(r'\.(text|data|bss|ram0_data|ram0_bss|boot_info|cache_ram_data|cache_ram_bss)', name):
            fail('Unsupported allocated section: ' + name)
        nobits = typ == 8
        if not nobits:
            payload += size
            if re.fullmatch(r'\.(text|data|ram0_data|cache_ram_data)', name): app_image += size
            elif name != '.boot_info': fail('Allocated section is not covered by FM1 packaging: ' + name)
        sections.append({'name': name, 'address': addr, 'bytes': size, 'nobits': nobits})
    result = {'passed': True, 'elf_sha256': sha(elf), 'allocated_image_bytes': payload, 'app_image_bytes': app_image,
        'startup_entry_verified': True, 'startup_entry': entry, 'instrument_ready': engine_ready,
        'image_definition': 'Sum of ELF allocated non-NOBITS sections; excludes bootloader/filesystem packaging',
        'sections': sections, 'heap_symbols': heap, 'runtime_heap_bytes': heap_bytes, 'minimum_runtime_heap_bytes': 49152,
        'classic_acl_tx_bytes': acl['tx'], 'classic_acl_rx_bytes': acl['rx'], 'registration_tables_verified': True,
        'rtos_abi_verified': True, 'audio_callbacks_in_sram': True, 'extra_audio_symbols_in_sram': extra,
        'bluetooth_and_usb_midi_linked': True, 'usb_audio_playback_and_capture_linked': True, 'bluetooth_audio_absent': False,
        'ble_roles': 'peripheral/central', 'lvgl_absent': True, 'active_bluetooth_discovery_linked': True,
        'application_callbacks_verified': True, 'board_validation': 'not performed',
        'checked_by': 'tools/fm1fw.py (Linux port of Build.ps1 Test-Firmware)'}
    open(report, 'w').write(json.dumps(result, indent=2))
    print('FM1: %d bytes app image; SRAM/BLE/USB checks passed (heap %d bytes)' % (app_image, heap_bytes))

def map_inputs(build):
    """Input sections from the link map: {(class, origin): bytes}, where
    class is the section name up to its first function suffix (.text,
    .volatile_ram_code, .volatile_ram.fm1, .bss, ...) and origin is 'app'
    (our objects and the LTO blob), 'engine' or 'libc'."""
    lines = open(os.path.join(build, 'sdk.map'), encoding='utf-8', errors='replace').read().splitlines()
    pat = re.compile(r'^\s*(\.\S+)?\s+0x([0-9a-fA-F]+)\s+0x([0-9a-fA-F]+)\s+(\S.*)$')
    classes = ('.volatile_ram_code', '.volatile_ram.fm1', '.volatile_ram', '.non_volatile_ram', '.sram',
               '.text', '.rodata', '.data', '.bss', '.common', 'COMMON')
    out = {}; cur = None
    for line in lines:
        m = pat.match(line)
        if not m:
            t = line.strip(); cur = t if (t.startswith('.') or t == 'COMMON') and ' ' not in t else None
            continue
        sec = m.group(1) or cur; cur = None
        size = int(m.group(3), 16); obj = m.group(4)
        if not sec or not size or obj.startswith('0x'): continue
        cls = next((c for c in classes if sec == c or sec.startswith(c + '.')), None)
        if not cls: continue
        origin = 'engine' if 'libfm1_engine.a' in obj else 'libc' if '.a(' in obj else 'app'
        out[(cls, origin)] = out.get((cls, origin), 0) + size
    return out

def ram(build, nmfile, baseline=None):
    """RAM and image numbers from the link map, optionally against a
    baseline build (stock FM1 Open) so the fart synth's share is visible."""
    rep = json.load(open(os.path.join(build, 'firmware-report.json')))
    info, _, _ = parse_nm(nmfile)
    cur = map_inputs(build)
    out = {'app_image_bytes': rep['app_image_bytes'], 'image_limit_bytes': IMAGE_LIMIT,
           'image_headroom_bytes': IMAGE_LIMIT - rep['app_image_bytes'],
           'runtime_heap_bytes': rep['runtime_heap_bytes'], 'minimum_runtime_heap_bytes': 49152,
           'sections': {s['name']: s['bytes'] for s in rep['sections']},
           'app_input_sections': {k[0]: v for k, v in sorted(cur.items()) if k[1] == 'app'},
           'fart_symbols': {n: {'bytes': e['size'], 'kind': e['kind'], 'sram': in_sram(e)}
                            for n, e in sorted(info.items()) if e['size'] and (n.startswith('fart') or n in FART_STATICS)}}
    if baseline:
        brep = json.load(open(os.path.join(baseline, 'firmware-report.json')))
        base = map_inputs(baseline)
        out['baseline'] = baseline
        out['delta_vs_baseline'] = {
            'app_image_bytes': rep['app_image_bytes'] - brep['app_image_bytes'],
            'runtime_heap_bytes': rep['runtime_heap_bytes'] - brep['runtime_heap_bytes'],
            'app_input_sections': {k[0]: cur.get(k, 0) - base.get(k, 0) for k in sorted(set(cur) | set(base))
                                   if k[1] == 'app' and cur.get(k, 0) != base.get(k, 0)}}
    print(json.dumps(out, indent=2))

# Statics in app/fart.c worth naming in the RAM report (LTO keeps local names).
FART_STATICS = ('voice', 'block', 'types', 'rings', 'kit_maps', 'kit_map', 'record', 'factory', 'recipes')
# Largest app image Package.cs accepts: FlashLimit-UserSize-BtSize-MinimumVm-Area-AppData-383-64.
IMAGE_LIMIT = 0xff000 - 536576 - 4096 - 32768 - 0x4000 - 0x120 - 383 - 64

def fits(build):
    n = json.load(open(os.path.join(build, 'firmware-report.json')))['app_image_bytes']
    if n <= IMAGE_LIMIT:
        print('App image %d bytes fits the FM1 layout (limit %d, %d spare)' % (n, IMAGE_LIMIT, IMAGE_LIMIT - n)); return 0
    print('fm1fw: app image is %d bytes; the fixed FM1 layout (sdk/Package.cs: 32 KiB VM, 524 KiB user area) '
          'allows %d. Over by %d bytes. No package written.' % (n, IMAGE_LIMIT, n - IMAGE_LIMIT), file=sys.stderr)
    return 1

def _crc(data):
    v = 0
    for b in data:
        x = ((v >> 8) ^ b) << 8
        for _ in range(8): x = ((x << 1) ^ (0x1021 if x & 0x8000 else 0)) & 0xffff
        v = ((v << 8) & 0xffff) ^ x
    return v

def _cipher(buf, begin, length, state):
    for i in range(begin, begin + length):
        buf[i] ^= state & 0xff
        state = ((state << 1) ^ (0x1021 if state & 0x8000 else 0)) & 0xffff

def unpack(fwsc, outdir):
    """Undo Package.cs Wrap() and the app-area cipher; write flash.bin, ota.bin, app.bin."""
    raw = open(fwsc, 'rb').read()
    ufw = bytearray(); src = 0; product = ''
    # Wrap() inserts one product byte after every 47th byte of the first 940.
    while src < len(raw):
        ufw.append(raw[src]); n = len(ufw)
        if n <= 940 and n % 47 == 0:
            src += 1; idx = n // 47 - 1
            c = raw[src] - idx - 1
            if raw[src] != 125 and 32 <= c < 127: product += chr(c)
        src += 1
    head = bytearray(ufw[:224]); _cipher(head, 0, 64, 0xffff)
    total = struct.unpack_from('<I', head, 4)[0]
    files = []
    for i in range(2):
        rec = bytearray(ufw[64 + i * 80: 144 + i * 80]); _cipher(rec, 0, 80, 0xffff)
        off, size = struct.unpack_from('<II', rec, 8)
        name = bytes(rec[64:80]).split(b'\0')[0].decode()
        files.append((name, off, size))
    os.makedirs(outdir, exist_ok=True)
    flash = None
    for name, off, size in files:
        blob = bytes(ufw[off:off + size]); open(os.path.join(outdir, name), 'wb').write(blob)
        if name == 'flash.bin': flash = bytearray(blob)
    area, app_data = 0x4000, 0x120
    rec = bytearray(flash[area:area + 64])
    # Records are ciphered with PublicCode ^ (offset >> 2) per 32 bytes.
    for p in (0, 32): _cipher(rec, p, 32, 0x980f ^ (p >> 2))
    payload = struct.unpack_from('<I', rec, 8)[0]
    body = bytearray(flash[area:area + payload + 64])
    for p in range(0, payload + 64, 32): _cipher(body, p, min(32, payload + 64 - p), 0x980f ^ (p >> 2))
    app_rec = body[32:64]
    app_size = struct.unpack_from('<I', app_rec, 8)[0]
    app = bytes(body[app_data:app_data + app_size])
    open(os.path.join(outdir, 'app.bin'), 'wb').write(app)
    print(json.dumps({'product': product, 'total': total, 'files': files, 'app_bytes': app_size,
                      'app_crc_ok': _crc(app) == struct.unpack_from('<H', app_rec, 2)[0],
                      'app_sha256': hashlib.sha256(app).hexdigest()}, indent=2))

if __name__ == '__main__':
    cmd, args = sys.argv[1], sys.argv[2:]
    if cmd == 'preflight': preflight(*args)
    elif cmd == 'sources': print('\n'.join(sources(args[0])))
    elif cmd == 'identity': print(identity(args[0]))
    elif cmd == 'check': check(args[0], args[1], args[2], args[3:])
    elif cmd == 'ram': ram(*args)
    elif cmd == 'fits': sys.exit(fits(*args))
    elif cmd == 'unpack': unpack(*args)
    else: fail('unknown command ' + cmd)
