project('brother-j470', 'c',
  version: '0.1.0',
  meson_version: '>= 1.3',
  default_options: ['c_std=c17', 'warning_level=3', 'werror=true'])

cups_dep = dependency('cups')

libbrj_inc = include_directories('libbrj')
libbrj = static_library('brj',
  'libbrj/model.c',
  'libbrj/status.c',
  'libbrj/raster_util.c',
  'libbrj/passthru.c',
  include_directories: libbrj_inc,
  dependencies: cups_dep)
libbrj_dep = declare_dependency(
  link_with: libbrj,
  include_directories: libbrj_inc,
  dependencies: cups_dep)

# The PAPPL service. PAPPL is needed only here, never by libbrj.
pappl_dep = dependency('pappl', version: '>= 1.4')
brother_j470 = executable('brother-j470',
  'src/main.c',
  'src/driver.c',
  'src/system.c',
  c_args: ['-DVERSION="' + meson.project_version() + '"'],
  dependencies: [libbrj_dep, pappl_dep],
  install: true)

test_inc = include_directories('tests')
foreach t : ['model', 'status', 'raster_util', 'passthru']
  test(t, executable('test_' + t, 'tests/test_' + t + '.c',
    include_directories: test_inc,
    dependencies: libbrj_dep))
endforeach

mkpwg = executable('mkpwg', 'tests/integration/mkpwg.c',
  dependencies: cups_dep)
test('service-smoke', find_program('tests/integration/service-smoke.sh'),
  args: [brother_j470, mkpwg],
  depends: [brother_j470, mkpwg],
  timeout: 90)

if get_option('manual')
  executable('status_live', 'tests/manual/status_live.c',
    dependencies: libbrj_dep)
endif
