# AcuVoice for Speech Dispatcher, on NixOS and Sona Linux.
#
#   nix-build -E 'with import <nixpkgs> { config.allowUnfree = true; }; callPackage ./package.nix { }'
#
# What it installs:
#   bin/sd_acuvoice               the Speech Dispatcher module (linux/)
#   bin/acuvoice-say       says a text without Speech Dispatcher
#   bin/acuvoice-voice-setup   adds the voice to your own Speech Dispatcher
#   bin/acuvoice-settings  the engine's own settings
# nixos-module.nix adds the voice for everybody on a computer.
#
# License: this repository gives no license for the engine, which was rebuilt
# from a commercial program or carries data from one (README.md), so the
# package says "unfree". The files in linux/ are under the MIT license.
{ lib, stdenv, python3, coreutils, pipewire }:

stdenv.mkDerivation {
  pname = "acuvoice-speechd";
  version = "1.0.0";
  src = lib.cleanSource ./.;

  nativeBuildInputs = [ python3 ];
  dontConfigure = true;

  buildPhase = ''
    runHook preBuild
    make -j$NIX_BUILD_CORES CC=$CC build/libavlib.a
    $CC -std=gnu11 -O2 -Wall -Wextra -Ilinux -Iinclude -Isrc \
      -DSDM_DATADIR="\"$out/share/acuvoice\"" -o sd_acuvoice \
      linux/sd_engine.c linux/adapter.c build/libavlib.a -lpthread -lm
    runHook postBuild
  '';

  doCheck = true;
  checkPhase = ''
    runHook preCheck
    make -j$NIX_BUILD_CORES CC=$CC check SNDBANK="$PWD/data/Ulaw08Sb/" DICT="$PWD/data/Dictfls/"
    export SDM_DATADIR="$PWD/data"
    python3 linux/test_module.py ./sd_acuvoice
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    install -Dm755 sd_acuvoice $out/bin/sd_acuvoice
    mkdir -p $out/libexec/speech-dispatcher-modules $out/share/acuvoice
    ln -s $out/bin/sd_acuvoice $out/libexec/speech-dispatcher-modules/sd_acuvoice
    install -Dm644 linux/acuvoice.conf $out/etc/speech-dispatcher/modules/acuvoice.conf
    cp -r data/Ulaw08Sb data/Dictfls $out/share/acuvoice/
    for f in say settings voice-setup; do
      substitute linux/$f.sh $out/bin/acuvoice-$f \
        --subst-var-by shell ${stdenv.shell} --subst-var out \
        --subst-var-by coreutils ${coreutils} \
        --subst-var-by module acuvoice --subst-var-by command acuvoice \
        --subst-var-by title "AcuVoice"
      chmod 755 $out/bin/acuvoice-$f
    done
    mkdir -p $out/share/applications
    substitute linux/voice-setup.desktop $out/share/applications/acuvoice-voice-setup.desktop \
      --subst-var-by command acuvoice --subst-var-by title "AcuVoice"
    runHook postInstall
  '';

  passthru.speechdModules = [ "acuvoice" ];

  meta = {
    description = "AcuVoice 3.02 (1999), an American English voice made of recorded speech, for Speech Dispatcher";
    homepage = "https://github.com/joshknnd1982/acuvoice-c89";
    license = lib.licenses.unfree;
    platforms = [ "x86_64-linux" ];
    mainProgram = "acuvoice-say";
  };
}
