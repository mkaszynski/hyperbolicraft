{
  lib,
  stdenv,
  cmake,
  pkg-config,
  makeWrapper,
  makeDesktopItem,
  copyDesktopItems,
  SDL2,
  SDL2_ttf,
  expat,
  fontconfig,
  freetype,
  harfbuzz,
  glib,
  gmp,
  libGL,
  libpng,
  libsysprof-capture,
  pcre2,
  dejavu_fonts,
}:

stdenv.mkDerivation {
  pname = "hyperbolicraft";
  version = "0.1.0";
  src = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./CMakeLists.txt
      ./assets
      ./src
      ./tests
    ];
  };

  nativeBuildInputs = [
    cmake
    pkg-config
    makeWrapper
    copyDesktopItems
  ];
  buildInputs = [
    SDL2
    SDL2_ttf
    expat
    fontconfig
    freetype
    harfbuzz
    glib
    gmp
    libGL
    libpng
    libsysprof-capture
    pcre2
  ];
  doCheck = true;

  desktopItems = [
    (makeDesktopItem {
      name = "hyperbolicraft";
      desktopName = "Hyperbolicraft";
      comment = "Explore and build in a hyperbolic block world";
      exec = "hyperbolicraft";
      icon = "hyperbolicraft";
      categories = [ "Game" ];
    })
  ];

  postInstall = ''
    install -Dm644 "$out/share/hyperbolicraft/grass.png" \
      "$out/share/icons/hicolor/16x16/apps/hyperbolicraft.png"
    wrapProgram "$out/bin/hyperbolicraft" \
      --set-default HYPERBOLICRAFT_FONT "${dejavu_fonts}/share/fonts/truetype/DejaVuSans.ttf"
  '';

  meta = {
    description = "Native block game with hyperbolic horizontal geometry";
    mainProgram = "hyperbolicraft";
    platforms = lib.platforms.linux;
  };
}
