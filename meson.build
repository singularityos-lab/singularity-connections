project('singularity-connections', 'c',
  version: '0.1.0',
  meson_version: '>= 0.59.0'
)

i18n = import('i18n')
fs = import('fs')
add_project_arguments('-DGETTEXT_PACKAGE="singularity-connections"', language: 'c')
subdir('po')

foundation_binary = get_option('foundation_binary')

if get_option('legacy_vala')
  add_languages('vala', native: false)

  gtk_dep = dependency('sit-1', version: '>= 4.16')
  gee_dep = dependency('gee-0.8')
  json_dep = dependency('json-glib-1.0')
  secret_dep = dependency('libsecret-1')
  freerdp_dep = dependency('freerdp3', required: get_option('rdp'))
  freerdp_client_dep = dependency('freerdp-client3', required: get_option('rdp'))
  winpr_dep = dependency('winpr3', required: get_option('rdp'))

  libsingularity_dep = dependency('singularity-1.0',
    fallback: ['libsingularity', 'libsingularity_dep']
  )

  if not meson.is_subproject() and libsingularity_dep.type_name() == 'internal'
    libsingularity_vapi_dir = join_paths(meson.project_build_root(), 'subprojects', 'libsingularity')
    add_project_arguments(['--vapidir=' + libsingularity_vapi_dir], language: 'vala')
  endif

  sources = files(
    'legacy/src/store.vala',
    'legacy/src/window.vala',
    'legacy/src/search.vala',
    'legacy/src/agent_intents.vala',
    'legacy/src/app.vala',
  )
  m_dep = meson.get_compiler('c').find_library('m', required: false)
  deps = [gtk_dep, gee_dep, json_dep, secret_dep, m_dep, libsingularity_dep]
  vala_args = ['--vapidir=' + meson.current_source_dir() / 'legacy' / 'vapi']

  link_with = []
  have_rdp = freerdp_dep.found() and freerdp_client_dep.found() and winpr_dep.found()
  if have_rdp
    rdp_bridge = static_library('rdp-bridge', 'legacy/src/rdp-bridge.c',
      dependencies: [dependency('glib-2.0'), freerdp_dep, freerdp_client_dep, winpr_dep])
    sources += files('legacy/src/rdp.vala')
    link_with += rdp_bridge
    vala_args += ['--pkg=rdpbridge']
  else
    sources += files('legacy/src/rdp-missing.vala')
  endif

  executable('singularity-connections',
    sources,
    vala_args: vala_args,
    include_directories: include_directories('legacy/src'),
    link_with: link_with,
    dependencies: deps,
    install: true
  )

  test_des = executable('des-test', files('legacy/tests/des_test.vala'),
    dependencies: [gtk_dep, gee_dep, libsingularity_dep])
  test('des', test_des)
  test_address = executable('address-test', files('legacy/src/store.vala', 'legacy/tests/address_test.vala'),
    dependencies: [dependency('gio-2.0'), gee_dep, json_dep, secret_dep])
  test('address', test_address)
elif foundation_binary == ''
  foundationc = find_program('foundationc')
  run_command('foundation', 'package', 'prepare', meson.current_source_dir() / 'singularity-connections', check: true)
  custom_target('singularity-connections',
    output: 'singularity-connections',
    command: [foundationc, 'build', meson.current_source_dir() / 'singularity-connections',
              '--backend', 'llvm', '-o', '@OUTPUT@'],
    build_always_stale: true,
    build_by_default: true,
    install: true,
    install_dir: get_option('bindir')
  )
else
  install_data(foundation_binary,
    rename: 'singularity-connections',
    install_mode: 'rwxr-xr-x',
    install_dir: get_option('bindir')
  )
endif

if not get_option('legacy_vala')
  rdp_deps = [
    dependency('freerdp3', required: get_option('rdp')),
    dependency('freerdp-client3', required: get_option('rdp')),
    dependency('winpr3', required: get_option('rdp')),
    dependency('threads'),
  ]
  if rdp_deps[0].found() and rdp_deps[1].found() and rdp_deps[2].found()
    shared_module('rdp', 'rdp/rdp-bridge.c',
      name_prefix: '',
      include_directories: include_directories('singularity-connections/native'),
      dependencies: rdp_deps,
      gnu_symbol_visibility: 'hidden',
      install: true,
      install_dir: get_option('prefix') / 'lib' / 'singularity-connections'
    )
  endif
endif

install_data('data/dev.sinty.connections.xml',
  install_dir: get_option('datadir') / 'mime' / 'packages'
)
install_data('data/dev.sinty.connections.desktop',
  install_dir: get_option('datadir') / 'applications'
)

install_data('data/dev.sinty.connections.search-provider.ini',
  rename: 'dev.sinty.connections.ini',
  install_dir: get_option('datadir') / 'singularity' / 'search-providers'
)

service_conf = configuration_data()
service_conf.set('bindir', get_option('prefix') / get_option('bindir'))
configure_file(
  input: 'data/dev.sinty.connections.service.in',
  output: 'dev.sinty.connections.service',
  configuration: service_conf,
  install_dir: get_option('datadir') / 'dbus-1' / 'services'
)

if fs.exists('data/icons/dev.sinty.connections.svg')
  install_data('data/icons/dev.sinty.connections.svg',
    install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps'
  )
endif

iride = find_program('iride', required: get_option('iride'))
if iride.found()
  custom_target('iride-icon',
    input: 'data/icons/iride/iride.json',
    output: 'dev.sinty.connections.iride',
    depend_files: files(
      'data/icons/iride/layers/000.svg',
      'data/icons/iride/layers/001.svg',
      'data/icons/iride/layers/002.svg',
      'data/icons/iride/layers/003.svg',
      'data/icons/iride/layers/004.svg',
      'data/icons/iride/layers/005.svg',
      'data/icons/iride/layers/006.svg',
      'data/icons/iride/layers/007.svg',
      'data/icons/iride/layers/008.svg',
      'data/icons/iride/layers/009.svg',
      'data/icons/iride/layers/010.svg',
      'data/icons/iride/layers/011.svg',
      'data/icons/iride/layers/012.svg',
      'data/icons/iride/layers/013.svg',
      'data/icons/iride/layers/014.svg',
      'data/icons/iride/layers/015.svg',
      'data/icons/iride/layers/016.svg',
      'data/icons/iride/layers/017.svg',
      'data/icons/iride/layers/018.svg',
      'data/icons/iride/layers/019.svg',
      'data/icons/iride/layers/020.svg',
    ),
    command: [iride, 'build', meson.current_source_dir() / 'data' / 'icons' / 'iride', '@OUTPUT@'],
    install: true,
    install_dir: get_option('datadir') / 'icons' / 'hicolor' / 'scalable' / 'apps'
  )
endif

install_subdir('guide/C',
  install_dir: get_option('datadir') / 'singularity' / 'help'
)
