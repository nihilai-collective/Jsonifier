vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO nihilai-collective/jsonifier
    REF "v${VERSION}"
    SHA512 9a1f6d72e8daddeaa13b35784ac6a3dad760b94a5389226ae3b04b7a5782879368cff41dfbd7a65febc34729bf78b531377db194c74ef0e42dcc9a4c3ad575ea
    HEAD_REF main
)

vcpkg_from_github(
    OUT_SOURCE_PATH DETECTION_SOURCE_PATH
    REPO nihilai-collective/voided-hw-detection
    REF fa9ffa7f2745be065ec1250733246a6f7e044730
    SHA512 3135225b04fac6b2a0801ac0816f66c5ff4f96f78e3611ed3bf3f57e0a3dde4351f8cd1921e05b3b5dfe5040362da3bea03c3bc700815dc260954ad3d5f14ab6
    HEAD_REF main
)

set(VCPKG_BUILD_TYPE release)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        "-DFETCHCONTENT_SOURCE_DIR_VOIDED_HW_DETECTION=${DETECTION_SOURCE_PATH}"
)

vcpkg_cmake_install()

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/License.md" "${SOURCE_PATH}/Third_Party_Licenses.md")
