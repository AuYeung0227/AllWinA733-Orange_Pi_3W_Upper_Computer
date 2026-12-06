# 被测进程通过命令行、临时目录、私有 D-Bus 或 ALSA null 运行。
sh = find_program('sh')
dbus_session = find_program('dbus-run-session')
repo = meson.project_source_root()
here = meson.current_source_dir()
core_paths = []
foreach source : core
  core_paths += [repo / source]
endforeach

t_core = executable('test_core', 'test_core.c', core_paths,
                    include_directories: inc, dependencies: receiver_deps)
# 此用例替换 libc 的 fstatvfs。Meson 的大文件宏会把 glibc 调用改名为 fstatvfs64。
t_archive = executable('test_archive', 'test_archive.c', core_paths, c_args: ['-U_FILE_OFFSET_BITS'],
                       link_args: ['-Wl,--wrap=fstatvfs'],
                       include_directories: inc, dependencies: receiver_deps)
t_enroll = executable('test_enrollment', 'test_enrollment.c', core_paths,
                      repo / paths['ENROLL_CAPTURE'], repo / paths['VOICE_STORE'],
                      include_directories: inc, dependencies: receiver_deps + [sqlite])
fake_bluez = executable('fake_bluez', 'fake_bluez.c', include_directories: inc, dependencies: receiver_deps)
foreach name, program : {'protocol-wav': t_core, 'archive-recovery': t_archive, 'enrollment': t_enroll}
  test(name, sh, args: [here / 'test_core.sh', program])
endforeach
test('receiver-cli', sh, args: [here / 'test_cli.sh', receiver])
test('ble-private-bus', dbus_session,
     args: ['--', sh.full_path(), here / 'test_ble.sh', receiver, fake_bluez], timeout: 120)

t_analysis = executable('test_analysis', 'test_analysis.c', repo / paths['ANALYSIS_CORE'],
                        repo / paths['WAV_LAYOUT'], include_directories: inc)
t_analysis_cli = executable('test_analysis_cli', 'fake_analysis_models.c', repo / paths['ANALYSIS_MAIN'],
                            repo / paths['ANALYSIS_CORE'], repo / paths['WAV_LAYOUT'], include_directories: inc)
test('analysis-wav-and-turns', t_analysis)
test('analysis-cli', sh, args: [here / 'test_analysis_cli.sh', t_analysis_cli, t_analysis], timeout: 90)

if have_screen
  test('screen-help', screen, args: ['--help'])
  t_fb = executable('test_screen', 'test_screen.c', repo / paths['SCREEN_FB'],
                    include_directories: inc, link_args: ['-Wl,--wrap=ioctl'])
  t_touch = executable('test_screen_touch', 'test_screen_touch.c', repo / paths['SCREEN_TOUCH'],
                       include_directories: inc)
  t_receiver = executable('test_screen_receiver', 'test_screen_receiver.c', repo / paths['SCREEN_RECEIVER'],
                          include_directories: inc, dependencies: util)
  t_playback = executable('test_screen_playback', 'test_screen_playback.c', repo / paths['SCREEN_ARCHIVE'],
                          repo / paths['WAV_LAYOUT'], repo / paths['SCREEN_PLAYBACK'], repo / paths['SCREEN_DIALOGUE'],
                          include_directories: inc, dependencies: [sqlite, json, alsa])
  test('framebuffer', t_fb)
  test('touch', t_touch)
  test('receiver-pty', t_receiver)
  test('panel-private-bus', dbus_session,
       args: ['--', sh.full_path(), here / 'test_screen_live.sh', t_receiver, receiver, fake_bluez], timeout: 90)
  test('panel-preview-and-playback', sh,
       args: [here / 'test_screen_panel.sh', screen, get_option('screen_font'), t_playback], timeout: 90)
endif

if get_option('examples')
  test('wav-example', sh, args: [here / 'test_wav_example.sh', wav_example, t_analysis])
endif
