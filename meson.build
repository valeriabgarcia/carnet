project('carnet', 'c', 'cpp',
  version : '0.9.20',
  meson_version: '>=1.3',
  default_options: ['cpp_std=c++23', 'warning_level=2', 'buildtype=release'],
)

add_project_arguments('-Wno-missing-field-initializers', language: 'cpp')

windows = host_machine.system() == 'windows'
if windows
  add_project_arguments('-D_POSIX_THREAD_SAFE_FUNCTIONS', language: 'cpp') # localtime_r()
  # std::print() needs its terminal support from here.
  add_project_link_arguments('-lstdc++exp', language: 'cpp')
endif

toolkit = subproject('luciole')
asset_install_dir = get_option('datadir') / 'carnet' / 'assets'
subdir('assets/fonts')

app_id = 'local.carnet.Notes'
conf = configuration_data()
conf.set_quoted('CARNET_VERSION', meson.project_version())
conf.set_quoted('CARNET_APP_ID', app_id)
conf.set_quoted('CARNET_INSTALL_ASSETS_DIR', get_option('prefix') / asset_install_dir)
configure_file(output: 'carnet_config.h', configuration: conf)

# Vault files and Markdown, without the UI, so tests link them alone.
core_deps = [dependency('glib-2.0'), dependency('json-glib-1.0')]
core_lib = static_library('carnet-core', ['src/vault.cpp', 'src/markdown.cpp', 'src/attachments.cpp', 'src/table.cpp', 'src/cloud.cpp', 'src/find.cpp'], dependencies: core_deps)
core_dep = declare_dependency(link_with: core_lib, include_directories: include_directories('src'),
  dependencies: core_deps)

if windows
  # Makes UTF-8 the character set of file names, and gives the program its icon.
  rc = import('windows')
  utf8_rc = rc.compile_resources('assets/windows/utf8.rc', depend_files: 'assets/windows/utf8.manifest')
  carnet_sources = ['src/clipboard_win32.cpp', 'src/file_dialog_win32.cpp',
    rc.compile_resources('assets/windows/carnet.rc',
      depend_files: ['assets/windows/utf8.rc', 'assets/windows/utf8.manifest', 'assets/windows/carnet.ico'])]
  carnet_deps = [meson.get_compiler('cpp').find_library('ole32'), meson.get_compiler('cpp').find_library('uuid')]
else
  utf8_rc = []
  carnet_sources = ['src/clipboard.cpp', 'src/file_dialog.cpp']
  carnet_deps = [dependency('libportal'), dependency('wayland-client')]
endif

carnet_exe = executable('carnet',
  carnet_sources + ['src/main.cpp', 'src/cli.cpp', 'src/window.cpp', 'src/window_sidebar.cpp', 'src/window_notes.cpp',
   'src/window_dialogs.cpp', 'src/window_panels.cpp', 'src/window_graph.cpp', 'src/window_format.cpp', 'src/window_cards.cpp',
   'src/reader_selection.cpp', 'src/table_view.cpp', 'src/window_pictures.cpp', 'src/window_find.cpp', 'src/picture_decoder.cpp'],
  dependencies: [toolkit.get_variable('carnet_ui_dep'), core_dep, carnet_deps, dependency('pangocairo'),
                 dependency('gdk-pixbuf-2.0')],
  win_subsystem: 'windows',
  install: true,
)

if not windows
  install_data('assets/' + app_id + '.desktop', install_dir: get_option('datadir') / 'applications')
  install_data('assets/' + app_id + '.svg', install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps')
endif
install_data('LICENSE', toolkit.get_variable('luciole_license'),
  rename: ['LICENSE', 'LICENSE.luciole'],
  install_dir: get_option('datadir') / 'licenses/carnet',
)

test('markdown', executable('markdown-test', ['tests/markdown.cpp', utf8_rc], dependencies: [core_dep]))
test('vault', executable('vault-test', ['tests/vault.cpp', utf8_rc], dependencies: [core_dep]))
test('table', executable('table-test', ['tests/table.cpp', utf8_rc], dependencies: [core_dep]))
test('find', executable('find-test', ['tests/find.cpp', utf8_rc], dependencies: [core_dep]))
test('attachments', executable('attachments-test', ['tests/attachments.cpp', utf8_rc], dependencies: [core_dep]))
test('cloud', executable('cloud-test', ['tests/cloud.cpp', utf8_rc], dependencies: [core_dep]))
test('cli', executable('cli-test', ['tests/cli.cpp', utf8_rc], dependencies: [core_dep]), args: [carnet_exe],
  timeout: 300) # starts Carnet a dozen times, which virus scanners can make slow
