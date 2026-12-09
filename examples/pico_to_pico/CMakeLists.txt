# Builds two firmwares from one source: flash one onto each Pico.
foreach(ROLE sender echo)
    set(TARGET_NAME pico_to_pico_${ROLE})

    add_executable(${TARGET_NAME}
            pico_to_pico.c
            )

    string(TOUPPER ${ROLE} ROLE_UPPER)
    target_compile_definitions(${TARGET_NAME} PRIVATE ROLE_${ROLE_UPPER}=1)

    target_link_libraries(${TARGET_NAME}
            pico_stdlib
            hardware_spi
            hardware_dma
            hardware_pio
            ETHERNET_FILES
            IOLIBRARY_FILES
            PORT_COMMON_FILES
            )

    pico_enable_stdio_usb(${TARGET_NAME} 1)
    pico_enable_stdio_uart(${TARGET_NAME} 0)

    pico_add_extra_outputs(${TARGET_NAME})
endforeach()

# Full duplex version: both boards send and receive at once. Flash pico_to_pico_a on one, pico_to_pico_b on the other.
foreach(BOARD a b)
    set(TARGET_NAME pico_to_pico_${BOARD})

    add_executable(${TARGET_NAME}
            pico_to_pico_duplex.c
            )

    string(TOUPPER ${BOARD} BOARD_UPPER)
    target_compile_definitions(${TARGET_NAME} PRIVATE BOARD_${BOARD_UPPER}=1)

    target_link_libraries(${TARGET_NAME}
            pico_stdlib
            hardware_spi
            hardware_dma
            hardware_pio
            ETHERNET_FILES
            IOLIBRARY_FILES
            PORT_COMMON_FILES
            )

    pico_enable_stdio_usb(${TARGET_NAME} 1)
    pico_enable_stdio_uart(${TARGET_NAME} 0)

    pico_add_extra_outputs(${TARGET_NAME})
endforeach()
