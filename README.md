# Pinpass

Pinpass is a small X11 pinentry for GnuPG, written in C11 with [CUI](https://github.com/mattmezza/cui). It opens on demand for operations such as signing a Git commit, uses the current Xresources palette, and exits when GnuPG closes the connection.

<p>
  <img src="media/unlock.png" alt="Pinpass unlock prompt with part of a masked sample passphrase selected" width="440">
  <img src="media/confirm.png" alt="Pinpass confirmation prompt with Cancel and Allow actions" width="440">
</p>

## Install

```sh
curl -fsSLO https://raw.githubusercontent.com/mattmezza/pinpass/main/install.sh
sh install.sh
```

The installer verifies the release checksum and replaces `~/.local/bin/pinpass` atomically. Run it again to upgrade, pass `--version v0.1.0` to install a specific release, or set `--prefix /usr/local` for a system-wide destination. Releases contain static Linux executables for x86-64 and arm64.

From source, install a C/C++ toolchain, Make, CMake, Ninja, Python 3, curl, pkg-config, and the development packages for X11, Xext, Xrandr, xkbcommon, FreeType, HarfBuzz, and Fontconfig. The first build downloads a checksum-pinned CUI source snapshot.

```sh
make
sudo make clean install
```

## Use with GnuPG

1. Run `pinpass --preview` to check the prompt and `pinpass --doctor` to check X11 and configuration.
2. Set `pinentry-program /home/you/.local/bin/pinpass` in `~/.gnupg/gpg-agent.conf`. Use the absolute path to your installed executable.
3. Run `gpgconf --reload gpg-agent` and sign as usual with `git commit -S`.

GnuPG controls its own caching policy, so an already cached passphrase can skip the prompt. To switch back, restore the previous `pinentry-program` line or remove it and reload gpg-agent. If an agent started in another session is using stale display information, run `gpg-connect-agent updatestartuptty /bye` from the active X11 session.

The passphrase field is ready for typing as soon as the prompt opens. **Left/Right** move by character, **Ctrl+Left/Right** move by word, and **Home/End** move to the ends of the field. Hold **Shift** with a movement key to select, or press **Ctrl+A** to select all. Typing or pasting replaces the selection. **Backspace/Delete** erase in either direction, **Ctrl+Backspace/Delete** erase by word, and **Ctrl+U** clears the field. **Ctrl+V** or **Shift+Insert** pastes single-line text from the X11 clipboard.

**Enter** submits, **Esc** cancels, and **Tab** cycles through controls. Long descriptions scroll with the mouse wheel or **Page Up** and **Page Down**. For a two-button confirmation, focus starts on Cancel unless the caller explicitly selects Confirm.

## Configure

The shipped [config.ini](config.ini) lists every default. Copy it to `${XDG_CONFIG_HOME:-$HOME/.config}/pinpass/config.ini` and uncomment the settings you want to override. `pinpass --print-config` prints the same file, and `--config PATH` selects a different one.

The precedence is built-in defaults, global Xresources, `mwm.*`, `pinpass.*`, then INI values. Pinpass follows the mwm foreground, background, selection, and outline colors. The `pinpass.accent`, `pinpass.accentText`, and `pinpass.cornerRadius` resources override the shared palette. Geist and Geist Mono are embedded. Custom fonts can use Fontconfig patterns or absolute paths.

Pinpass reads the current X11 session DPI when each prompt opens. It uses `Xft/DPI` from XSETTINGS, then `Xft.dpi` from Xresources, and defaults to 96 DPI. Window and font sizes are configured in logical pixels at 96 DPI. At 144 DPI the prompt scales to 150%, with its size constrained by the selected monitor. `pinpass --doctor` reports the session DPI and scale.

### Launch and scripts

Add these entries to your Launch config. The same workflows are available from the shell with `launch workflow "Pinpass preview..."` and `launch workflow "Pinpass diagnostics..."`. [Launch](https://github.com/mattmezza/launch)

```ini
[workflow Pinpass preview...]
keywords=gpg gnupg pinentry password signing theme
command=pinpass --preview

[workflow Pinpass diagnostics...]
keywords=gpg gnupg pinentry check config display
command=pinpass --diagnostics
```

Use `--preview=retry`, `--preview=repeat`, `--preview=confirm`, or `--preview=message` to exercise the other screens with disposable text. Preview prints no passphrase. Scripts can check `--doctor`, read `--print-config`, and use GnuPG's normal commands to request an interactive prompt.

### Privacy and compatibility

The passphrase field displays one masked dot per character and grabs the keyboard by default. Set `hide-length=true` in `[interaction]` to display a fixed mask. Pinpass keeps the entered passphrase in locked memory, clears it after use, disables core dumps, and sends the result to gpg-agent over the Assuan pipe. Pasting reads the clipboard on demand and leaves its contents under the source application's control. Pinpass disables copying from the field, external input methods, and external passphrase caches. Other clients on a shared X11 server can still observe or inject input, so use a trusted X session.

Pinpass supports entry, confirmation, messages, cancellation, timeouts, and repeated entry. GnuPG performs passphrase validation and any enforced quality checks. If a display is unavailable, the helper returns a pinentry error. SSH-only sessions can use a separate agent configured for a terminal pinentry. The prompt and protocol are independent of the X11 host code, which leaves room for a Wayland host.

## Development

`make check` runs DPI scaling, Assuan, and Git signing tests inside Xvfb with disposable data. Its additional dependencies are Xvfb, xauth, xclip, xdotool, xmodmap, xrdb, Git, and GnuPG.

From a clean, pushed `main`, run `make release name=v0.1.0` with an authenticated `gh`. This starts a draft release. GitHub Actions builds and tests both static executables before attaching them with their checksums and publishing. Retry a failed draft through the same command from its source commit.

Pinpass is MIT licensed. Its fonts are from Geist, and its icons are from Heroicons. [License](LICENSE) · [Geist](https://github.com/vercel/geist-font) · [Heroicons](https://heroicons.com/)
