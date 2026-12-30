# SPDX-License-Identifier: GPL-3.0-or-later
project('brother-j470', 'c',
  version: '0.3.2',
  license: 'GPL-3.0-or-later',
  license_files: 'LICENSE',
  meson_version: '>= 1.3',
  default_options: ['c_std=c17', 'warning_level=3', 'werror=true'])

cups_dep = dependency('cups')
m_dep = meson.get_compiler('c').find_library('m', required: false)
jpeg_dep = dependency('libjpeg')
png_dep = dependency('libpng')
xml_dep = dependency('libxml-2.0', version: '>= 2.9')
threads_dep = dependency('threads')

libbrj_inc = include_directories('libbrj')
libbrj = static_library('brj',
  'libbrj/model.c',
  'libbrj/status.c',
  'libbrj/enlarge.c',
  'libbrj/raster_util.c',
  'libbrj/passthru.c',
  'libbrj/hbp_settings.c',
  'libbrj/hbp_compress.c',
  'libbrj/hbp_band.c',
  'libbrj/hbp_direction.c',
  'libbrj/hbp_passes.c',
  'libbrj/hbp_writer.c',
  'libbrj/color.c',
  'libbrj/halftone.c',
  'libbrj/page.c',
  'libbrj/filters.c',
  'libbrj/hbp_jpeg.c',
  'libbrj/dots.c',
  'libbrj/ink.c',
  'libbrj/ink_tables.c',
  'libbrj/head.c',
  'libbrj/net.c',
  'libbrj/hbp_job.c',
  'libbrj/scan_proto.c',
  'libbrj/scan_page.c',
  'libbrj/scan.c',
  'libbrj/scan_out.c',
  'libbrj/escl_xml.c',
  'libbrj/skey.c',
  'libbrj/util.c',
  include_directories: libbrj_inc,
  dependencies: [cups_dep, m_dep, jpeg_dep, png_dep, xml_dep, threads_dep])
libbrj_dep = declare_dependency(
  link_with: libbrj,
  include_directories: libbrj_inc,
  dependencies: [cups_dep, m_dep, jpeg_dep, png_dep, xml_dep, threads_dep])

# The PAPPL service. PAPPL is needed only here, never by libbrj.
pappl_dep = dependency('pappl', version: '>= 1.4')
# The /buttons login checks PAM directly: PAPPL's global auth also made
# Print-Job require credentials, which CUPS does not send.
pam_dep = dependency('pam', version: '>= 1.4')
avahi_dep = dependency('avahi-client')
brother_j470 = executable('brother-j470',
  'src/main.c',
  'src/driver.c',
  'src/rendering.c',
  'src/devlock.c',
  'src/escl.c',
  'src/escl_http.c',
  'src/escl_dnssd.c',
  'src/system.c',
  'src/system_config.c',
  'src/buttons.c',
  'src/buttons_conf.c',
  'src/button_action.c',
  'src/buttons_web.c',
  'src/webauth.c',
  c_args: ['-DVERSION="' + meson.project_version() + '"'],
  dependencies: [libbrj_dep, pappl_dep, pam_dep, avahi_dep, threads_dep],
  install: true)

test_inc = include_directories('tests')
foreach t : ['enlarge', 'filters', 'hbp_jpeg', 'model', 'status', 'raster_util', 'passthru', 'hbp_settings',
           'color', 'halftone', 'ink', 'dots', 'page', 'hbp_direction', 'head', 'scan_proto', 'scan_page', 'scan_out', 'escl_xml', 'skey',
           'util']
  test(t, executable('test_' + t, 'tests/test_' + t + '.c',
    include_directories: test_inc,
    dependencies: libbrj_dep))
endforeach

# Also round-trips every row of the Brother captures when they are present.
test('hbp_compress', executable('test_hbp_compress', 'tests/test_hbp_compress.c',
  include_directories: test_inc,
  c_args: ['-DBRJ_FIXTURES_DIR="' + meson.project_source_root() / 'fixtures' / 'private' + '"'],
  dependencies: libbrj_dep), timeout: 120)

test('hbp_writer', executable('test_hbp_writer', 'tests/test_hbp_writer.c',
  include_directories: test_inc,
  dependencies: libbrj_dep), timeout: 120)

resolver_wrap = ['-Wl,--wrap=getaddrinfo']
connect_test_wraps = {
  'net': resolver_wrap + [
    '-Wl,--wrap=freeaddrinfo,--wrap=connect,--wrap=poll,--wrap=getsockopt,--wrap=pthread_create',
  ],
  'scan': resolver_wrap + ['-Wl,--wrap=connect,--wrap=close,--wrap=poll'],
  'hbp_job': resolver_wrap,
}
foreach t : ['net', 'hbp_job', 'scan']
  test(t, executable('test_' + t, 'tests/test_' + t + '.c',
    include_directories: test_inc,
    link_args: connect_test_wraps.get(t, []),
    dependencies: [libbrj_dep, threads_dep]), timeout: 120)
endforeach

test('buttons_conf', executable('test_buttons_conf', 'tests/test_buttons_conf.c',
  'src/buttons_conf.c',
  include_directories: [test_inc, include_directories('src')],
  dependencies: libbrj_dep))

test('buttons', executable('test_buttons', 'tests/test_buttons.c',
  'src/buttons.c', 'src/button_action.c', 'src/buttons_conf.c', 'src/devlock.c',
  include_directories: [test_inc, include_directories('src')],
  dependencies: [libbrj_dep, threads_dep]), timeout: 120)

test('button_action', executable('test_button_action', 'tests/test_button_action.c',
  'src/button_action.c', 'src/buttons_conf.c',
  include_directories: [test_inc, include_directories('src')],
  dependencies: [libbrj_dep, threads_dep]))

test('webauth', executable('test_webauth', 'tests/test_webauth.c', 'src/webauth.c',
  include_directories: [test_inc, include_directories('src')],
  dependencies: [cups_dep, pam_dep]))

test('devlock', executable('test_devlock', 'tests/test_devlock.c', 'src/devlock.c',
  include_directories: [test_inc, include_directories('src')],
  dependencies: threads_dep))

test('system_config', executable('test_system_config', 'tests/test_system_config.c',
  'src/system_config.c',
  include_directories: [test_inc, include_directories('src')]))

test('rendering', executable('test_rendering', 'tests/test_rendering.c',
  'src/rendering.c',
  include_directories: [test_inc, include_directories('src')],
  dependencies: libbrj_dep))

test('escl_core', executable('test_escl_core', 'tests/test_escl_core.c',
  'src/escl.c', 'src/devlock.c',
  link_args: resolver_wrap,
  include_directories: [test_inc, include_directories('src')],
  dependencies: [libbrj_dep, threads_dep]))

test('escl_http_host', executable('test_escl_http_host', 'tests/test_escl_http_host.c',
  'src/escl_http.c', 'src/escl.c', 'src/devlock.c',
  include_directories: [test_inc, include_directories('src')],
  dependencies: [libbrj_dep, threads_dep]))

test('escl_dnssd', executable('test_escl_dnssd', 'tests/test_escl_dnssd.c',
  'src/escl_dnssd.c',
  include_directories: [test_inc, include_directories('src')],
  dependencies: avahi_dep))

brj = executable('brj', 'src/brj.c', dependencies: libbrj_dep, install: true)

# Our encoder against Brother's captures; skips without fixtures/private/hbp or gs.
# Python suites run with verbosity=2 so every skipped case and its reason
# appears in meson-logs/testlog.txt.
python3 = find_program('python3')
test('pages', python3,
  args: ['-I', meson.project_source_root() / 'tests' / 'tools' / 'test_pages.py'])
test('measure', python3,
  args: ['-I', meson.project_source_root() / 'tests' / 'tools' / 'test_measure.py'])
# Skips the patch reader's cases without numpy and Pillow.
test('scanread', python3,
  args: ['-I', meson.project_source_root() / 'tests' / 'tools' / 'test_scanread.py'],
  timeout: 120)

# Capture-tool decoders: synthetic cases always run; cases that replay
# fixtures/private/{hbp,scan,skey} are logged as skipped (with the reason)
# when those captures are absent.
# hbpdump decodes every HBP capture (~2.5 min with fixtures present).
foreach t : [['hbpdump', 'test_hbpdump.py', 600],
             ['scandump', 'test_scandump.py', 120],
             ['scantrace', 'test_scantrace.py', 30],
             ['skey-probe', 'test_skey_probe.py', 30]]
  test(t[0], python3,
    args: ['-I', meson.project_source_root() / 'tests' / 'tools' / t[1]],
    timeout: t[2])
endforeach

test('hbp-encoder', python3,
  args: ['-I', meson.project_source_root() / 'tests' / 'tools' / 'test_hbp_encoder.py'],
  env: {'BRJ': brj.full_path()},
  depends: brj,
  timeout: 600)

# Every dot of plain pages against Brother's Linux filter captures, when they
# are present.
rawdots = executable('rawdots', 'tests/tools/rawdots.c', dependencies: libbrj_dep)
test('plain-exact', python3,
  args: ['-I', meson.project_source_root() / 'tests' / 'tools' / 'test_plain_exact.py'],
  env: {'RAWDOTS': rawdots.full_path()},
  depends: rawdots,
  timeout: 300)

# The pass engine alone, fed with the rows of the Windows captures.
hbp_replay = executable('test_hbp_replay', 'tests/test_hbp_replay.c',
  dependencies: libbrj_dep)
foreach k : range(8)
  test('hbp-replay-@0@'.format(k), hbp_replay, args: ['--shard', '@0@'.format(k), '8'],
    env: {'WINDOWS_CAPTURES': meson.project_source_root() / 'fixtures' / 'private' / 'win-vm' / 'captures'},
    timeout: 120)
endforeach

# Every byte against the Windows driver's own streams, when they are present.
genpwg = executable('genpwg', 'tools/rig/print/windows/genpwg.c',
  dependencies: cups_dep)
wincmp = executable('wincmp', 'tools/rig/print/windows/cmp.c')
test('windows-exact', python3,
  args: ['-I', meson.project_source_root() / 'tests' / 'tools' / 'test_windows_exact.py'],
  env: {'BRJ': brj.full_path(), 'GENPWG': genpwg.full_path(), 'WINCMP': wincmp.full_path()},
  depends: [brj, genpwg, wincmp],
  is_parallel: false,
  timeout: 600)

# `brj scan` against fake54921.py: synthetic always, capture replay when
# fixtures/private/scan is present.
test('scan-cli', python3,
  args: ['-I', meson.project_source_root() / 'tests' / 'tools' / 'test_brj_scan.py'],
  env: {'BRJ': brj.full_path()},
  depends: brj,
  timeout: 900)

test('escl-service', python3,
  args: ['-I', meson.project_source_root() / 'tests/integration/test_escl.py'],
  env: {'BRJ_SERVICE': brother_j470.full_path(),
        'BRJ_SCAN_FAKE': meson.project_source_root() / 'tests/integration/fake54921.py'},
  depends: brother_j470,
  timeout: 300)

# Every scan the Windows drivers made, when the captures are present.
pngraw = executable('pngraw', 'tests/integration/pngraw.c', dependencies: libbrj_dep)
foreach k : range(4)
  test('windows-scan-@0@'.format(k), python3,
    args: ['-I', meson.project_source_root() / 'tests/integration/test_windows_scan.py',
           '--shard', '@0@/4'.format(k)],
    env: {'BRJ': brj.full_path(), 'BRJ_SERVICE': brother_j470.full_path(),
          'BRJ_SCAN_FAKE': meson.project_source_root() / 'tests/integration/fake54921.py',
          'PNGRAW': pngraw.full_path()},
    depends: [brj, brother_j470, pngraw],
    timeout: 600)
endforeach

test('buttons-service', python3,
  args: ['-IB', meson.project_source_root() / 'tests/integration/test_buttons.py'],
  env: {'BRJ_SERVICE': brother_j470.full_path(),
        'BRJ_SCAN_FAKE': meson.project_source_root() / 'tests/integration/fake54921.py',
        'BRJ_SKEY_FAKE': meson.project_source_root() / 'tests/integration/fakeskey.py'},
  depends: brother_j470,
  timeout: 300)

mkpwg = executable('mkpwg', 'tests/integration/mkpwg.c',
  dependencies: cups_dep)
test('hbp-cli', python3,
  args: ['-I', meson.project_source_root() / 'tests' / 'tools' / 'test_brj_hbp.py'],
  env: {'BRJ': brj.full_path(), 'MKPWG': mkpwg.full_path()},
  depends: [brj, mkpwg])
test('service-smoke', find_program('tests/integration/service-smoke.sh'),
  args: [brother_j470, mkpwg, brj],
  depends: [brother_j470, mkpwg, brj],
  timeout: 420)

if get_option('manual')
  executable('status_live', 'tests/manual/status_live.c',
    dependencies: libbrj_dep)
endif

# systemd --user unit. <datadir>/systemd/user is on the user manager's search
# path for /usr, /usr/local and ~/.local prefixes alike (<prefix>/lib is not
# for ~/.local).
unit_dir = get_option('systemd_user_unit_dir')
if unit_dir == ''
  unit_dir = get_option('prefix') / get_option('datadir') / 'systemd' / 'user'
endif
configure_file(
  input: 'systemd/brother-j470.service.in',
  output: 'brother-j470.service',
  configuration: {
    'BINDIR': get_option('prefix') / get_option('bindir'),
    'DOCDIR': get_option('prefix') / get_option('datadir') / 'doc' / 'brother-j470',
  },
  install: true,
  install_dir: unit_dir)
install_data('docs/usage.md', install_dir: get_option('datadir') / 'doc' / 'brother-j470')
