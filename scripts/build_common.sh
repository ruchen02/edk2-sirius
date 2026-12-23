# Allow the EDK2 checkout and workspace to live outside this directory, e.g.
#   EDK2_DIR=~/edk2 WORKSPACE=~/build ./scripts/gl24a71.sh
: "${EDK2_DIR:=$PWD/../edk2}"
: "${EDK2_PLATFORMS_DIR:=$PWD/../edk2-platforms}"
: "${WORKSPACE:=$PWD/workspace}"

export PACKAGES_PATH=${PACKAGES_PATH:-$EDK2_DIR:$EDK2_PLATFORMS_DIR:$PWD}
export WORKSPACE
. "$EDK2_DIR/edksetup.sh"

