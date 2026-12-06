#!/usr/bin/env bash
#
# Install rk3588-deploy.service: rk3588_deploy on the camera, restarted by systemd when it fails
# or hangs. It is installed, not enabled or started.
#
# One-time board setup, needs root: the unit goes to /etc/systemd/system.
# Run on the board: sudo bash <board root>/deploy/sh/env/install_service.sh
# Then:
#   sudo systemctl enable --now rk3588-deploy   start now and at every boot
#   journalctl -u rk3588-deploy -f              follow the log
#   sudo systemctl stop rk3588-deploy           stop it before running rk3588_deploy by hand:
#                                               both need the camera and the NPU

set -euo pipefail

readonly UNIT_NAME="rk3588-deploy.service"
readonly UNIT_DIR="/etc/systemd/system"

main() {
  local here deploy_dir user
  here="$(cd "$(dirname "$0")" && pwd)"
  deploy_dir="$(cd "${here}/../.." && pwd)"
  if [[ "${EUID}" -ne 0 ]]; then
    echo "error: run as root: sudo bash $0" >&2
    exit 1
  fi
  user="${SUDO_USER:-}"
  if [[ -z "${user}" || "${user}" == "root" ]]; then
    echo "error: run it with sudo from the user that owns ${deploy_dir}" >&2
    exit 1
  fi
  if [[ ! -x "${deploy_dir}/bin/rk3588_deploy" ]]; then
    echo "error: ${deploy_dir}/bin/rk3588_deploy is missing: sync the build first" >&2
    exit 1
  fi
  sed -e "s|@USER@|${user}|g" -e "s|@DEPLOY_DIR@|${deploy_dir}|g" \
    "${here}/${UNIT_NAME}" > "${UNIT_DIR}/${UNIT_NAME}"
  chmod 644 "${UNIT_DIR}/${UNIT_NAME}"
  systemctl daemon-reload
  systemd-analyze verify "${UNIT_DIR}/${UNIT_NAME}"
  echo "installed ${UNIT_DIR}/${UNIT_NAME}; start it with: sudo systemctl enable --now rk3588-deploy"
}

main "$@"
