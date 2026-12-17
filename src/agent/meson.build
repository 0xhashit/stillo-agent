# stillo-agent: the AI agent overlay (double tap of Shift). Packaged on its own (stillo-agent); see packaging/arch/PKGBUILD.
gnome = import('gnome')
agent_libexec = get_option('prefix') / get_option('libexecdir') / 'stillo'
agent_bindir = get_option('prefix') / get_option('bindir')
agent_ui = gnome.compile_resources('agent-ui', 'stillo-agent.gresource.xml', source_dir: '.')
# Desktop control on Stillo's Wayland session goes through the compositor's private protocol.
agent_scanner = find_program('wayland-scanner')
agent_wl = [
  custom_target('stillo-agent-input-v1-client-protocol.h', input: '../wayland/stillo-agent-input-v1.xml',
    output: 'stillo-agent-input-v1-client-protocol.h', command: [agent_scanner, 'client-header', '@INPUT@', '@OUTPUT@']),
  custom_target('stillo-agent-input-v1-client-protocol.c', input: '../wayland/stillo-agent-input-v1.xml',
    output: 'stillo-agent-input-v1-protocol.c', command: [agent_scanner, 'private-code', '@INPUT@', '@OUTPUT@']),
]
executable('stillo-agent',
  ['main.c', 'json.c', 'store.c', 'providers.c', 'oauth.c', 'run.c', 'tools.c', 'rules.c', 'vm.c', 'context.c',
   'input.c', 'wlinput.c', 'voice.c', 'mcp.c', 'images.c', 'quick.c', agent_ui, agent_wl],
  dependencies: [dependency('gtk+-3.0'), dependency('gtk-layer-shell-0'), dependency('webkit2gtk-4.1'),
                 dependency('libsoup-3.0'), dependency('json-glib-1.0'), dependency('libsecret-1'),
                 dependency('gio-unix-2.0'), dependency('wayland-client')],
  c_args: ['-DSTILLO_LIBEXEC="' + agent_libexec + '"', '-D_GNU_SOURCE'],
  install: true)
# The agent's own computer (FlintVM): a bounded launcher, a setup command that fixes what `flint doctor` reports,
# the slice that caps it, the storage mount (enabled only by the setup command) and the polkit action for that step.
install_data('flint/stillo-flint', 'flint/stillo-flint-setup', install_dir: get_option('bindir'), install_mode: 'rwxr-xr-x')
install_data('flint/stillo-flint.slice', install_dir: get_option('prefix') / 'lib/systemd/user')
install_data('flint/srv-stillo-flint.mount', install_dir: get_option('prefix') / 'lib/systemd/system')
install_data('flint/org.stillo.agent.flint.policy', install_dir: get_option('datadir') / 'polkit-1/actions')
install_data('stillo-agent-vosk', install_dir: get_option('libexecdir') / 'stillo', install_mode: 'rwxr-xr-x')
install_data('org.stillo.agent.gschema.xml', install_dir: get_option('datadir') / 'glib-2.0' / 'schemas')
install_data('org.stillo.Agent.desktop', install_dir: get_option('datadir') / 'applications')
install_data('org.stillo.Agent.svg', install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps')
install_data('stillo-agent-symbolic.svg', install_dir: get_option('datadir') / 'icons/hicolor/scalable/status')
agent_service = configuration_data()
agent_service.set('BINDIR', agent_bindir)
configure_file(input: 'org.stillo.Agent.service.in', output: 'org.stillo.Agent.service',
               configuration: agent_service, install_dir: get_option('datadir') / 'dbus-1/services')
# "Translate" in the right-click menu of GTK 3 apps; Stillo's session adds it to GTK_MODULES when installed.
shared_module('stillo-agent-translate', 'gtk-module/translate-module.c', dependencies: [dependency('gtk+-3.0')],
              install: true, install_dir: get_option('libdir') / 'gtk-3.0' / 'modules')
