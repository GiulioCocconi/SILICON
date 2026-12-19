#  Copyright (c) 2026. Giulio Cocconi
#
#  This program is free software: you can redistribute it and/or modify
#  it under the terms of the GNU General Public License as published by
#  the Free Software Foundation, either version 3 of the License, or
#  (at your option) any later version.
#
#  This program is distributed in the hope that it will be useful,
#  but WITHOUT ANY WARRANTY; without even the implied warranty of
#  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#  GNU General Public License for more details.
#
#  You should have received a copy of the GNU General Public License
#  along with this program.  If not, see <http://www.gnu.org/licenses/>.
{ pkgs, git-hooks, system }:
let
  prek = pkgs.writeShellScript "prek" ''
    # Register this wrapper as the Git hook command so it can collect the log.
    if [[ "''${1-}" == install ]]; then
      shift
      exec ${pkgs.lib.getExe pkgs.prek} install --hook-command "$0" "$@"
    fi

    hook_log="$(${pkgs.coreutils}/bin/mktemp)" || exit 1
    trap '${pkgs.coreutils}/bin/rm -f "$hook_log"' EXIT

    status=0
    ${pkgs.lib.getExe pkgs.prek} "$@" 3>>"$hook_log" || status=$?
    if [[ -s "$hook_log" ]]; then
      ${pkgs.coreutils}/bin/cat "$hook_log" >&2
      printf '\n' >&2
    fi
    exit "$status"
  '';
in
git-hooks.lib.${system}.run {
  src = ../.;
  package = pkgs.symlinkJoin {
    name = "prek-with-hook-logs-${pkgs.prek.version}";
    paths = [ pkgs.prek ];
    inherit (pkgs.prek) meta;
    passthru.pname = "prek";
    postBuild = ''
      ln -sfn ${prek} "$out/bin/prek"
      ln -s prek "$out/bin/pre-commit"
    '';
  };
  hooks = {
    format-code = {
      enable = true;
      name = "Check staged C++ formatting";
      entry = "${pkgs.python3}/bin/python ${../ci/git-clang-format} --diff --staged --extensions cpp,hpp --binary ${pkgs.clang-tools}/bin/clang-format --";
      files = "\\.(cpp|hpp)$";
      # git-clang-format batches share a temporary Git index.
      require_serial = true;
      stages = [ "pre-commit" ];
      # The wrapper prints the log after prek finishes drawing progress.
      raw.log_file = "/dev/fd/3";
    };

    pr-compliance = {
      enable = true;
      name = "Check PR compliance";
      entry = "${pkgs.python3}/bin/python ${../ci/check-pr-compliance.py}";
      pass_filenames = false;
      stages = [ "manual" ];
      always_run = true;
      raw.log_file = "/dev/fd/3";
    };
  };
}
