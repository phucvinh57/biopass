# The Nix checks, evaluated by inner.sh inside the nixos/nix container.
#   repo  a copy of flake.nix, flake.lock and nix/ (the code under test)
#   deb   the .deb to repackage instead of the release download
# Everything comes from the copied flake, so its lock pins nixpkgs.
{ repo, deb }:

let
  system = "x86_64-linux";
  flake = builtins.getFlake "path:${repo}";
  inherit (flake.inputs) nixpkgs;
  pkgs = nixpkgs.legacyPackages.${system};
  inherit (pkgs) lib;

  # package.nix as the flake exports it, with only the source swapped.
  # autoPatchelfHook fails the build on any library it cannot find.
  package = flake.packages.${system}.biopass.overrideAttrs {
    src = builtins.path {
      path = deb;
      name = baseNameOf deb;
    };
  };

  # A minimal system with the module on, as a user would enable it.
  nixos = nixpkgs.lib.nixosSystem {
    inherit system;
    modules = [
      flake.nixosModules.biopass
      {
        boot.loader.grub.enable = false;
        fileSystems."/" = {
          device = "/dev/null";
          fsType = "ext4";
        };
        system.stateVersion = lib.trivial.release;
        programs.biopass = {
          enable = true;
          inherit package;
        };
      }
    ];
  };
in
{
  inherit package;
  nixpkgsVersion = lib.version;

  # Evaluated, not built: proves the module and its PAM rules evaluate.
  toplevel = nixos.config.system.build.toplevel;
  pamText = lib.genAttrs nixos.config.programs.biopass.services (
    name: nixos.config.security.pam.services.${name}.text
  );
  tmpfilesRules = nixos.config.systemd.tmpfiles.rules;

  # autoPatchelfHook checks that libraries exist, not symbol versions:
  # resolve every symbol of every shipped ELF against nixpkgs' glibc.
  elfCheck =
    pkgs.runCommand "biopass-elf-check"
      {
        nativeBuildInputs = [
          pkgs.file
          pkgs.glibc.bin
        ];
      }
      ''
        bad=0
        while IFS= read -r -d "" f; do
          case "$(file -b "$f")" in ELF*) ;; *) continue ;; esac
          res=$(ldd -r "$f" 2>&1) || true
          if printf '%s\n' "$res" | grep -E 'not found|undefined symbol|version .GLIBC'; then
            echo "^^ in $f"
            bad=1
          fi
        done < <(find ${package} -type f -print0)
        [ "$bad" = 0 ] && touch "$out"
      '';

  pamTest = import ./pam-test.nix {
    inherit pkgs package;
    module = flake.nixosModules.biopass;
  };
}
