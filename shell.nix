{ pkgs ? import <nixpkgs> {} }:
pkgs.mkShell {
  nativeBuildInputs = with pkgs; [ cmake pkg-config xvfb-run xorg.xorgserver ];
  buildInputs = with pkgs; [
    SDL2 SDL2_ttf expat fontconfig freetype harfbuzz glib gmp libGL libpng libsysprof-capture pcre2
  ];
  HYPERBOLICRAFT_FONT = "${pkgs.dejavu_fonts}/share/fonts/truetype/DejaVuSans.ttf";
}
