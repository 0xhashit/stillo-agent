# Builds stillo-agent from this checkout:  makepkg -f
# Each build gets a date-based version, so pacman -U always treats it as an upgrade.
pkgname=stillo-agent
pkgver=0.1.0
pkgrel=1
pkgdesc='Stillo Agent: an AI agent overlay (double tap of Shift) with Claude, ChatGPT and other models, approved local commands, sub-agents and projects'
arch=('x86_64')
url='https://stillo.org'
license=('Apache-2.0')
depends=(stillo gtk3 gtk-layer-shell webkit2gtk-4.1 libsoup3 json-glib libsecret glib2 wayland)
makedepends=(meson ninja pkgconf wayland gtk3 gtk-layer-shell webkit2gtk-4.1 libsoup3 json-glib libsecret)
optdepends=(
  'claude-code: the Claude Code provider, which uses your own Claude sign-in'
  'grim: screenshots of your screen as context, on Wayland'
  'imagemagick: screenshots of your screen as context, on Xorg'
  'xdotool: desktop control on Xorg (off unless you turn it on)'
  'python: voice input with Vosk'
  'libpulse: voice input (parecord records the microphone)'
  'curl: downloading the Vosk voice model'
  'gnome-keyring: keeps API keys (any Secret Service provider works)'
)
options=(!debug)

_tree="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" 2>/dev/null && pwd)"
[[ -f "$_tree/meson.build" ]] || _tree="${startdir:-.}"

pkgver() {
  local base
  base=$(sed -n "s/^project('stillo-agent', *'c', *version: *'\([^']*\)'.*/\1/p" "$_tree/meson.build")
  printf '%s.r%s' "${base:-0}" "$(date -u +%Y%m%d.%H%M%S)"
}

build() {
  meson setup "$srcdir/build" "$_tree" \
    --prefix /usr --libexecdir lib --sbindir bin \
    --buildtype plain --auto-features enabled --wrap-mode nodownload -D b_pie=true
  meson compile -C "$srcdir/build"
}

package() {
  meson install -C "$srcdir/build" --destdir "$pkgdir" --no-rebuild
  install -Dm644 "$_tree/NOTICE" "$pkgdir/usr/share/licenses/$pkgname/NOTICE"
}
