# Overrides vcpkg's own libremidi port (5.4.3), which lacks later fixes for
# freeing SysEx buffers when a WinMM input port is closed. Remove this directory
# and the overlay entry in vcpkg-configuration.json once a release has them.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO celtera/libremidi
    REF 1f62921ad06ea7cde180d3dd392d24e6b3e07627
    SHA512 a0967725a7c523a167670a64b8b947bcdfb167e819e8ae762520643b9cae2a84440075119601b5c7faa67ab043c2eb03212cc0a9ae7718aad5092f4a986cc62c
    HEAD_REF master
)

# WinMM only: the other Windows backends need extra SDK packages.
vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DLIBREMIDI_NO_BOOST=ON
        -DLIBREMIDI_NO_JACK=ON
        -DLIBREMIDI_NO_KDMAPI=ON
        -DLIBREMIDI_NO_KEYBOARD=ON
        -DLIBREMIDI_NO_NETWORK=ON
        -DLIBREMIDI_NO_PIPEWIRE=ON
        -DLIBREMIDI_NO_WINMIDI=ON
        -DLIBREMIDI_NO_WINUWP=ON
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup(CONFIG_PATH lib/cmake/libremidi)

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE.md")
