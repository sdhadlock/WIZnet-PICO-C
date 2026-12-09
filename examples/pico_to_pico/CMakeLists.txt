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
