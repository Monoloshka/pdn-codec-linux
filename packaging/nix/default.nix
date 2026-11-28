# Nix / NixOS.
#
# Сборка из корня проекта:
#   nix-build packaging/nix -A pdn-codec      (или nix-build -E 'with import <nixpkgs> {}; callPackage ./packaging/nix/package.nix {}')
#
# В Nix программы не ищут модули в общем каталоге системы, поэтому одного пакета мало:
# NixOS собирает общий кэш загрузчиков gdk-pixbuf из пакетов, перечисленных в настройке
# (см. packaging/README.md, раздел Nix):
#
#   { pkgs, ... }:
#   let pdn-codec = pkgs.callPackage /путь/к/pdn-codec/packaging/nix/package.nix { };
#   in {
#     environment.systemPackages = [ pdn-codec ];           # тип файла, миниатюры, pdn2png
#     programs.gdk-pixbuf.modulePackages = [ pdn-codec ];   # загрузчик для всех GTK-программ
#     environment.pathsToLink = [ "/share/thumbnailers" ];  # если миниатюры не появились
#   }
#
# НЕ ПРОВЕРЕНО на настоящем NixOS: собрано по документации, см. packaging/README.md.
{ pkgs ? import <nixpkgs> { } }:
{
  pdn-codec = pkgs.callPackage ./package.nix { };
}
