# Build toxic on Linux with `make`. Pass `--arg c-toxcore PATH` to use a local
# checkout.
{
  c-toxcore ? builtins.fetchGit {
    url = "https://github.com/iphydf/c-toxcore";
    ref = "refs/heads/array-params";
    submodules = true;
  },
}:
let
  inherit (import ((c-toxcore.outPath or c-toxcore) + "/other/android") { }) pkgs toxcore-desktop;
in
pkgs.mkShell {
  packages = with pkgs; [
    gnumake pkg-config toxcore-desktop ncurses libconfig curl
    # For calls, video, and notifications.
    openal freealut libopus libvpx libx11 libnotify
    # For QR codes.
    qrencode libpng
  ];
}
