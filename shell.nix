let
  nixpkgs = fetchTarball {
    url = "https://github.com/NixOS/nixpkgs/archive/58ac2f0e900fb9d4929b18f4e4c5864aeabeb978.tar.gz";
    sha256 = "0ak3ljpbbpr1k4wik4v9ippkn66am1wxyvmpn1g6jsmparxs933i";
  };
  pkgs = import nixpkgs {
    config = { };
    overlays = [ ];
  };

  mkFocisShell =
    stdenv:
    pkgs.mkShell.override { inherit stdenv; } {
      name = "focis-dev";

      nativeBuildInputs = with pkgs; [
        meson
        ninja
        pkg-config
      ];

      buildInputs = with pkgs; [
        zlib
        libarchive
        criterion
      ];

      packages = with pkgs; [
        gdb
        llvm
        clang-tools
        git
        git-lfs
      ];

      hardeningDisable = [ "fortify" ];
      shellHook = ''
        	echo "focis: $CC $($CC -dumpversion); meson $(meson --version)"
        	'';
    };
in
mkFocisShell pkgs.clangStdenv // { gcc = mkFocisShell pkgs.stdenv; }
