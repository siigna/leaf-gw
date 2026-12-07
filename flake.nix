{
  description = "leaf-gw: Nissan Leaf Chassis CAN longitudinal gateway decision core (host-testable)";

  inputs = {
    nixpkgs.url = "flake:nixpkgs";

    # RetroPilot ocelot firmware tree, built offline into the panda backend.
    ocelot = {
      url = "github:RetroPilot/ocelot";
      flake = false;
    };

    # Board fab outputs: jlcfootprint (pure Python, MIT) works out each part's
    # JLCPCB CPL rotation from the part's EasyEDA footprint.
    jlctools = {
      url = "github:Bouni/kicad-jlcpcb-tools";
      flake = false;
    };
  };

  outputs = { self, nixpkgs, ocelot, jlctools }:
    let
      systems = [ "x86_64-linux" "aarch64-linux" "x86_64-darwin" "aarch64-darwin" ];
      forAll = f: nixpkgs.lib.genAttrs systems (s: f nixpkgs.legacyPackages.${s});
      lib = nixpkgs.lib;
      # Board schematic tooling (hardware/board): SKiDL + KiCad 10's symbol and footprint libraries.
      boardEnv = pkgs: {
        KICAD9_SYMBOL_DIR = "${pkgs.kicad-small.libraries.symbols}/share/kicad/symbols";
        KICAD9_FOOTPRINT_DIR = "${pkgs.kicad-small.libraries.footprints}/share/kicad/footprints";
      };
      boardPython = pkgs: pkgs.python313.withPackages (ps: [ ps.skidl ]);
      # Board layout (hardware/board/layout): KiCad 10's pcbnew Python module,
      # kicad-cli, freerouting. pcbnew is built against pkgs.python3, so
      # `kicad-python` is that interpreter with pcbnew on its path.
      layoutTools = pkgs:
        let
          # manifold3d/trimesh/rtree/scipy/matplotlib: the enclosure (hardware/enclosure)
          py = pkgs.python3.withPackages (ps: [ ps.shapely ps.segno ps.manifold3d ps.trimesh ps.rtree ps.scipy ps.matplotlib ]);
          kicadPython = pkgs.writeShellScriptBin "kicad-python" ''
            export PYTHONPATH=${pkgs.kicad-small.src}/lib/${pkgs.python3.libPrefix}/site-packages''${PYTHONPATH:+:$PYTHONPATH}
            export JLCTOOLS=''${JLCTOOLS:-${jlctools}}
            exec ${py}/bin/python3 "$@"
          '';
        in [ kicadPython pkgs.kicad-small pkgs.freerouting pkgs.zip ];
    in {
      packages = forAll (pkgs: {
        # `nix build` compiles the pure core and runs the host test suite.
        default = pkgs.stdenv.mkDerivation {
          pname = "leaf-gw";
          version = "0.1.0";
          src = ./.;
          doCheck = true;
          nativeCheckInputs = [ pkgs.python3 ];
          buildPhase = ''
            $CC $NIX_CFLAGS_COMPILE -Wall -Wextra -O2 -std=c11 leaf_gw.c gw_engine.c test_leaf_gw.c -lm -o test_leaf_gw
            $CC $NIX_CFLAGS_COMPILE -Wall -Wextra -O2 -std=c11 gw_supervisor.c test_gw_supervisor.c -o test_gw_supervisor
          '';
          # the supervisor's mutation run proves its tests bite (tools/mutate_supervisor.py)
          checkPhase = "./test_leaf_gw && ./test_gw_supervisor && python3 tools/mutate_supervisor.py";
          installPhase = "mkdir -p $out/bin $out/include && cp test_leaf_gw test_gw_supervisor $out/bin/ && cp leaf_gw.h $out/include/";
        };
      }
      # The firmware images, both boards from one ocelot tree: leaf_gw (Ocelot)
      # and leaf_gw_board (our board, -DLEAF_GW_BOARD). STM32 cross build
      # (gcc-arm-embedded + scons), offline; copies the backend + core into the
      # tree, registers the scons projects, and signs with the debug cert.
      // lib.optionalAttrs pkgs.stdenv.hostPlatform.isLinux {
        ocelot-firmware = pkgs.stdenv.mkDerivation {
          pname = "leaf-gw-ocelot-firmware";
          version = "0.1.0";
          src = ./.;
          nativeBuildInputs = [
            pkgs.gcc-arm-embedded
            pkgs.scons
            pkgs.git
            (pkgs.python3.withPackages (ps: [ ps.pycryptodome ]))
          ];
          dontConfigure = true;
          buildPhase = ''
            runHook preBuild
            cp -r ${ocelot}/firmware octree
            chmod -R u+w octree
            mkdir -p octree/leaf_gw
            cp backends/panda/gw_panda.c octree/leaf_gw/main.c
            cp backends/panda/board_leaf_gw.h octree/boards/leaf_gw.h
            cp leaf_gw.c leaf_gw.h gw_engine.c gw_engine.h gw_supervisor.c gw_supervisor.h octree/leaf_gw/
            cp octree/smart_dsu/can.h octree/leaf_gw/can.h
            patchShebangs octree/crypto
            python3 backends/panda/ocelot_register.py octree/SConscript
            for p in leaf_gw leaf_gw_board leaf_gw_dev; do
              ( cd octree && PROJECT=$p scons -u -j"$NIX_BUILD_CORES" )
            done
            # build-time board selection took: only our image carries board_leaf_gw
            # (no grep -q: under pipefail an early exit can SIGPIPE nm; no `!`: set -e ignores it)
            arm-none-eabi-nm octree/obj/leaf_gw_board/leaf_gw_board.elf | grep ' board_leaf_gw$' > /dev/null
            if arm-none-eabi-nm octree/obj/leaf_gw/leaf_gw.elf | grep ' board_leaf_gw$' > /dev/null; then
              echo "Ocelot image carries board_leaf_gw"; exit 1
            fi
            # the dev image is the Ocelot one plus USB: no board_leaf_gw either
            if arm-none-eabi-nm octree/obj/leaf_gw_dev/leaf_gw_dev.elf | grep ' board_leaf_gw$' > /dev/null; then
              echo "dev image carries board_leaf_gw"; exit 1
            fi
            # all apps read the boot flag where the bootstub writes it (see check_boot_flag.py)
            python3 backends/panda/check_boot_flag.py arm-none-eabi-objdump \
              octree/obj/leaf_gw/leaf_gw.elf octree/obj/leaf_gw_board/leaf_gw_board.elf \
              octree/obj/leaf_gw_dev/leaf_gw_dev.elf
            runHook postBuild
          '';
          installPhase = ''
            mkdir -p $out
            cp octree/obj/bootstub.bin $out/bootstub.bin
            for p in leaf_gw leaf_gw_board leaf_gw_dev; do
              cp octree/obj/$p.bin.signed octree/obj/$p/$p.elf octree/obj/$p/$p.bin $out/
            done
          '';
        };

        # Stock RetroPilot chimera (USB, panda API) for the Ocelot as a bench / CAN
        # capture device, plus its bootstub. Built with -fcommon: with GCC >= 10 the
        # stock apps otherwise read a private copy of the boot flag and reset forever
        # before USB starts (our Ocelot, 2026-12-06; backends/panda/check_boot_flag.py).
        # Flash over ROM DFU: chimera.bin.signed at 0x08004000, bootstub.bin at 0x08000000.
        ocelot-chimera = pkgs.stdenv.mkDerivation {
          pname = "ocelot-chimera";
          version = "0.1.0";
          src = ./.;
          nativeBuildInputs = [
            pkgs.gcc-arm-embedded
            pkgs.scons
            pkgs.git
            (pkgs.python3.withPackages (ps: [ ps.pycryptodome ]))
          ];
          dontConfigure = true;
          buildPhase = ''
            runHook preBuild
            cp -r ${ocelot}/firmware octree
            chmod -R u+w octree
            substituteInPlace octree/SConscript --replace-fail '"-DGATEWAY",' '"-DGATEWAY", "-fcommon",'
            patchShebangs octree/crypto
            ( cd octree && PROJECT=chimera scons -u -j"$NIX_BUILD_CORES" )
            python3 backends/panda/check_boot_flag.py arm-none-eabi-objdump octree/obj/chimera/chimera.elf
            runHook postBuild
          '';
          installPhase = ''
            mkdir -p $out
            cp octree/obj/bootstub.bin octree/obj/chimera.bin.signed octree/obj/chimera/chimera.elf $out/
          '';
        };
      });

      # `nix run` the read-only phase-0 Chassis CAN validator on a candump log.
      apps = forAll (pkgs:
        let
          iccan = pkgs.writeShellScriptBin "leaf-iccan-check"
            ''exec ${pkgs.python3}/bin/python3 ${./tools/leaf_iccan_check.py} "$@"'';
        in {
          default = { type = "app"; program = "${iccan}/bin/leaf-iccan-check"; };
        });

      # `nix flake check` runs everything `make test` does: the C core plus both
      # host-testable Python pieces (the phase-0 validator and the openpilot
      # longitudinal mapping).
      checks = forAll (pkgs: {
        core = self.packages.${pkgs.system}.default;

        # Markdown lint (config: .markdownlint-cli2.yaml).
        markdown = pkgs.runCommand "leaf-gw-markdownlint" { nativeBuildInputs = [ pkgs.markdownlint-cli2 ]; } ''
          cp -r ${./.} src && chmod -R u+w src && cd src
          markdownlint-cli2 "**/*.md"
          touch $out
        '';

        iccan-validator = pkgs.runCommand "leaf-gw-iccan-validator-test" { } ''
          ${pkgs.python3}/bin/python3 ${./tools/leaf_iccan_check.py} --self-test
          touch $out
        '';

        # the dev image's host tool: status layout and CAN record decoding
        dev-tool = pkgs.runCommand "leaf-gw-dev-tool-test" { } ''
          ${pkgs.python3}/bin/python3 ${./tools/leaf_gw_dev.py} --self-test
          touch $out
        '';

        # Board schematic (SPEC.md phase 2): SKiDL ERC, outputs up to date,
        # safety-net, BOM and footprint checks, and the mutation tests.
        board-schematic = pkgs.runCommand "leaf-gw-board-schematic"
          ({ nativeBuildInputs = [ (boardPython pkgs) ]; } // boardEnv pkgs) ''
          cp -r ${./hardware/board} board && chmod -R u+w board
          HOME=$TMPDIR bash board/check.sh
          touch $out
        '';

        # Board layout (SPEC.md phase 3): DRC (errors, warnings, unconnected),
        # netlist parity, pair/plane/12 V/keepout/copper-safety/silkscreen checks,
        # their mutation tests, and the fab outputs being up to date.
        board-layout = pkgs.runCommand "leaf-gw-board-layout"
          ({ nativeBuildInputs = [ (boardPython pkgs) ] ++ layoutTools pkgs; } // boardEnv pkgs) ''
          cp -r ${./hardware/board} board && chmod -R u+w board
          HOME=$TMPDIR bash board/check_layout.sh
          touch $out
        '';

        # Enclosure (SPEC.md phase 6): STLs up to date, clearance to the board's
        # part hulls, seating, walls, openings, printability, and their mutation
        # tests. The slicer and the harness-plug stages skip here (no
        # orca-slicer in the check; the plug model isn't in the repo).
        enclosure = pkgs.runCommand "leaf-gw-enclosure"
          { nativeBuildInputs = layoutTools pkgs; } ''
          cp -r ${./hardware} hardware && chmod -R u+w hardware
          HOME=$TMPDIR bash hardware/enclosure/check.sh
          touch $out
        '';

        openpilot-long = pkgs.runCommand "leaf-gw-openpilot-long-test"
          { nativeBuildInputs = [ (pkgs.python3.withPackages (ps: [ ps.numpy ])) ]; } ''
          cp ${./openpilot/leaf_gw_long.py} leaf_gw_long.py
          cp ${./openpilot/test_leaf_gw_long.py} test_leaf_gw_long.py
          python3 test_leaf_gw_long.py
          touch $out
        '';
      }
      // lib.optionalAttrs pkgs.stdenv.hostPlatform.isLinux {
        # CI coverage that both firmware images (Ocelot, leaf-gw board) compile, link and sign.
        ocelot-firmware = self.packages.${pkgs.system}.ocelot-firmware;
        ocelot-chimera = self.packages.${pkgs.system}.ocelot-chimera;
      });

      devShells = forAll (pkgs: {
        # Host build/test: `make test` (C core + both Python suites).
        default = pkgs.mkShell {
          packages = [ pkgs.gcc pkgs.gnumake (pkgs.python3.withPackages (ps: [ ps.numpy ])) ];
        };

        # Build the panda/Ocelot firmware backend by hand inside an ocelot tree.
        panda = pkgs.mkShell {
          packages = [
            pkgs.gcc-arm-embedded
            pkgs.scons
            (pkgs.python3.withPackages (ps: [ ps.pycryptodome ]))
          ];
        };

        # Board design (hardware/board): `./hardware/board/check.sh`.
        # The 3D models (~450 MB) only feed layout/render.sh, so the checks don't pull them.
        hardware = pkgs.mkShell ({ packages = [ (boardPython pkgs) ] ++ layoutTools pkgs; } // boardEnv pkgs // {
          KICAD10_3DMODEL_DIR = "${pkgs.kicad-small.libraries.packages3d}/share/kicad/3dmodels";
        });

        # Enclosure (hardware/enclosure): everything in `hardware` plus the
        # slicer for the 3MF stage and gmsh for the harness-plug STEP.
        enclosure = pkgs.mkShell {
          inputsFrom = [ self.devShells.${pkgs.system}.hardware ];
          packages = [ pkgs.orca-slicer pkgs.gmsh ];
          KICAD10_3DMODEL_DIR = "${pkgs.kicad-small.libraries.packages3d}/share/kicad/3dmodels";
        };

        # Run the opendbc car-port and panda-safety patches' test suites.
        # opendbc needs Python < 3.13 (pycapnp); libsafety builds with cc + cffi.
        openpilot = pkgs.mkShell {
          # libsafety builds at -O0 -Werror; nix's _FORTIFY_SOURCE would make that fail.
          hardeningDisable = [ "fortify" ];
          packages = [
            pkgs.gcc
            (pkgs.python312.withPackages (ps: with ps; [
              numpy pycapnp zstandard cffi pytest hypothesis parameterized
              tqdm pytest-subtests pytest-xdist pycryptodome
              crcmod smbus2 pyzmq   # StarPilot's opendbc imports openpilot.system.hardware
            ]))
            pkgs.scons   # StarPilot's opendbc builds libsafety with it; after python so 3.12 wins on PATH
          ];
        };
      });
    };
}
