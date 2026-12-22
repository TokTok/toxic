# Tools needed by android/build-native.sh and Gradle on NixOS. Pass `--arg c-toxcore PATH` to use a
# checkout.
{
  c-toxcore ? builtins.fetchGit {
    url = "https://github.com/TokTok/c-toxcore";
    rev = "844cd6156236b66ee65f0a3ecea46502b1d31474";
    submodules = true;
  },
}:
let
  android = import ((c-toxcore.outPath or c-toxcore) + "/other/android") { };
  inherit (android) pkgs;
in
android.shell {
  platformVersions = [ "35" "36" ];
  buildToolsVersions = [ "35.0.0" ];
  packages = with pkgs; [
    gradle cmake ninja perl pkg-config-unwrapped gnumake curl xz which file ncurses
  ];
  # Keep the host assembler, linker, and nm out of the NDK builds.
  env.shellHook = "unset AS LD NM";
}
