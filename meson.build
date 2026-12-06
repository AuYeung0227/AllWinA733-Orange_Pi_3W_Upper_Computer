project('smartglass-upper', 'c', meson_version: '>=0.60.0',
        default_options: ['c_std=c11', 'warning_level=2'])

cc = meson.get_compiler('c')
paths = import('keyval').load('build-aux/sources.mk')
inc = include_directories(['include'] + paths['HEADER_DIRS'].split())
add_project_arguments('-D_POSIX_C_SOURCE=200809L', language: 'c')

dbus = dependency('dbus-1')
opus = dependency('opus')
threads = dependency('threads')
sqlite = dependency('sqlite3')
receiver_deps = [dbus, opus, threads]
core = [paths['PROTOCOL'], paths['RECORDING'], paths['ARCHIVE']]
ble_sources = core + [paths['BLUEZ']]
enrollment = [paths['ENROLL_CAPTURE'], paths['VOICE_STORE']]
receiver = executable('smartglass_upper', paths['RECEIVER_MAIN'], paths['ENV_CHECK'], ble_sources,
                      include_directories: inc, dependencies: receiver_deps)
executable('smartglass_enroll', paths['ENROLL_MAIN'], enrollment, ble_sources,
           include_directories: inc, dependencies: receiver_deps + [sqlite])

screen_option = get_option('screen')
drm = dependency('libdrm', required: screen_option)
ft = dependency('freetype2', required: screen_option)
alsa = dependency('alsa', required: screen_option)
json = dependency('json-c', required: screen_option)
util = cc.find_library('util', required: screen_option)
have_screen = drm.found() and ft.found() and alsa.found() and json.found() and util.found()
if have_screen
  panel_data = [paths['SCREEN_ARCHIVE'], paths['WAV_LAYOUT'], paths['SCREEN_DIALOGUE']]
  screen = executable('smartglass_screen', paths['SCREEN_MAIN'], panel_data, paths['SCREEN_FB'],
                      paths['SCREEN_DRM'], paths['SCREEN_PANEL'], paths['SCREEN_TOUCH'],
                      paths['SCREEN_RECEIVER'], paths['SCREEN_PLAYBACK'], paths['SCREEN_ENROLL'],
                      include_directories: inc, dependencies: [drm, ft, alsa, sqlite, json, util])
endif

analysis_core = [paths['ANALYSIS_CORE'], paths['WAV_LAYOUT']]
sherpa_root = get_option('sherpa_dir')
if sherpa_root != ''
  sherpa_lib = sherpa_root / 'lib'
  model_inc = [inc, include_directories(sherpa_root / 'include', is_system: true)]
  ort_dir = get_option('ort_include_dir')
  ort_deps = []
  if ort_dir != ''
    model_inc += [include_directories(ort_dir, is_system: true)]
  else
    ort_pkg = dependency('libonnxruntime', required: false)
    if not ort_pkg.found()
      ort_pkg = dependency('onnxruntime', required: false)
    endif
    if ort_pkg.found()
      ort_deps += [ort_pkg]
    elif not cc.has_header('onnxruntime_c_api.h', include_directories: model_inc)
      error('请用 -Dort_include_dir=绝对路径 指定包含 onnxruntime_c_api.h 的目录')
    endif
  endif
  model_deps = ort_deps + [cc.find_library('sherpa-onnx-c-api', dirs: [sherpa_lib]),
                           cc.find_library('onnxruntime', dirs: [sherpa_lib]), sqlite,
                           dependency('libcrypto'), dependency('fftw3f'),
                           cc.find_library('m'), cc.find_library('dl')]
  model_sources = analysis_core + [paths['ANALYSIS_MODELS'], paths['VOICE_GALLERY'],
                                   paths['VOICE_EMBED'], paths['VOICE_STORE'], paths['DIALOGUE'],
                                   paths['VOICE_NPU'], paths['ASR_HYBRID'], paths['ASR_FEATURES']]
  model_core = static_library('smartglass_model_core', model_sources,
                              include_directories: model_inc, dependencies: model_deps)
  foreach target, entry : {'smartglass_analyze': 'ANALYSIS_MAIN', 'smartglass_voice': 'VOICE_MAIN',
                            'smartglass_hub': 'HUB_MAIN'}
    executable(target, paths[entry], link_with: model_core, dependencies: model_deps,
               include_directories: model_inc, build_rpath: sherpa_lib)
  endforeach
endif

vip_root = get_option('vip_dir')
if vip_root != ''
  shared_library('smartglass_vip', paths['VIP_BACKEND'],
                 include_directories: include_directories(vip_root / 'inc', is_system: true),
                 dependencies: [threads, cc.find_library('NBGlinker', dirs: [vip_root]),
                                cc.find_library('VIPhal', dirs: [vip_root])], build_rpath: vip_root)
endif

if get_option('examples')
  wav_example = executable('wav_info', paths['WAV_EXAMPLE'], paths['WAV_LAYOUT'], include_directories: inc)
endif

if get_option('tests')
  subdir('test')
endif
