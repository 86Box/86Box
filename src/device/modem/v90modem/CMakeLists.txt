#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          CMake build script for the in-tree v90modem DSP library.
#
# Authors: RichardG, <richardg867@gmail.com>
#
#          Copyright 2026 RichardG.
#

set(V90MODEM_SPANDSP_SRCS
    spandsp/alloc.c
    spandsp/async.c
    spandsp/bit_operations.c
    spandsp/bitstream.c
    spandsp/complex_filters.c
    spandsp/complex_vector_float.c
    spandsp/complex_vector_int.c
    spandsp/crc.c
    spandsp/dds_float.c
    spandsp/dds_int.c
    spandsp/dtmf.c
    spandsp/echo.c
    spandsp/fsk.c
    spandsp/g711.c
    spandsp/godard.c
    spandsp/hdlc.c
    spandsp/logging.c
    spandsp/math_fixed.c
    spandsp/modem_connect_tones.c
    spandsp/modem_echo.c
    spandsp/power_meter.c
    spandsp/queue.c
    spandsp/silence_gen.c
    spandsp/tone_detect.c
    spandsp/tone_generate.c
    spandsp/v17rx.c
    spandsp/v17tx.c
    spandsp/v22bis_rx.c
    spandsp/v22bis_tx.c
    spandsp/v27ter_rx.c
    spandsp/v27ter_tx.c
    spandsp/v29rx.c
    spandsp/v29tx.c
    spandsp/v32bis.c
    spandsp/v34_logging.c
    spandsp/v34rx.c
    spandsp/v34rx_data.c
    spandsp/v34rx_phase3.c
    spandsp/v34rx_phase4_trn.c
    spandsp/v34tx.c
    spandsp/v42.c
    spandsp/v42bis.c
    spandsp/v8.c
    spandsp/vector_float.c
    spandsp/vector_int.c
)

set(V90MODEM_ENGINE_SRCS
    src/async_capture.c
    src/at_ms.c
    src/clear_channel.c
    src/clock_recovery.c
    src/data_stack.c
    src/k56flex.c
    src/k56flex_client.c
    src/k56flex_client_tx.c
    src/k56flex_probe.c
    src/k56flex_rxfe.c
    src/k56flex_startup.c
    src/k56flex_train.c
    src/k56flex_upstream.c
    src/k56flex_upstream_pcm.c
    src/k56flex_v8bis.c
    src/legacy_pcm_decode.c
    src/line_monitor.c
    src/media_clock.c
    src/mnp.c
    src/mnp5.c
    src/modem_engine.c
    src/near_echo.c
    src/p3_demod.c
    src/v250_ctl.c
    src/v25_automode.c
    src/v34_line_ec.c
    src/v34_pp_fit.c
    src/v44.c
    src/v8bis_fsm.c
    src/v8bis_ie.c
    src/v8bis_modem.c
    src/v8bis_msg.c
    src/v8bis_tones.c
    src/v90.c
    src/v90_analogue_fse.c
    src/v90_analogue_linear.c
    src/v90_analogue_phase3.c
    src/v90_analogue_phase4.c
    src/v90_analogue_pr4.c
    src/v90_analogue_rx.c
    src/v90_analogue_sd.c
    src/v90_analogue_tx.c
    src/v90_cp_live.c
    src/v90_cp_rx.c
    src/v90_dil_measure.c
    src/v90_dil_presets.c
    src/v90_sounder.c
    src/v91.c
    src/v92_analogue_audio.c
    src/v92_analogue_phase3.c
    src/v92_analogue_phase4.c
    src/v92_anspcm_decode.c
    src/v92_cp_rx.c
    src/v92_ja_decode.c
    src/v92_mh.c
    src/v92_mh_line.c
    src/v92_p3_eq.c
    src/v92_p3_rx.c
    src/v92_phase3_decode.c
    src/v92_phase3_ru.c
    src/v92_phase4_decode.c
    src/v92_prefilter.c
    src/v92_qc.c
    src/v92_rn.c
    src/v92_rsig.c
    src/v92_short_phase1_decode.c
    src/v92_su.c
    src/v92_tone_a.c
    src/v92_trn2u.c
    src/v92_upstream_data.c
    src/v92_upstream_rx.c
    src/vfc_frame.c
    src/vfc_mapper.c
    src/vfc_signature.c
    src/vfc_trellis.c
    src/vpcm_call.c
    src/vpcm_call_pair.c
    src/vpcm_cp.c
    src/vpcm_g711_stream.c
    src/vpcm_link.c
    src/vpcm_v91_session.c
    src/x2.c
    src/x2_client.c
    src/x2_mp_rx.c
    src/x2_session.c
    src/x2_sym.c
)

add_library(v90modem STATIC
    ${V90MODEM_SPANDSP_SRCS}
    ${V90MODEM_ENGINE_SRCS}
    v90modem_bridge.c
    v90m_peer_caller.c
    v90m_peer_answerer.c
    v90modem_pair.c
)

target_include_directories(v90modem
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/spandsp
)

target_compile_definitions(v90modem PRIVATE
    HAVE_CONFIG_H
    SPANDSP_STATIC
    V90MODEM_USE_MEDIA_CLOCK
    V90MODEM_EMBEDDED
    _USE_MATH_DEFINES
    bitstream_flush=spandsp_bitstream_flush
)

set_source_files_properties(v90modem_bridge.c PROPERTIES COMPILE_DEFINITIONS V90M_BRIDGE_IMPL)

if(MSVC)
    target_compile_options(v90modem PRIVATE /W0 /fp:precise "/FI${CMAKE_CURRENT_SOURCE_DIR}/v90m_embed.h")
else()
    target_compile_options(v90modem PRIVATE -w -Wno-error -ffp-contract=off -include "${CMAKE_CURRENT_SOURCE_DIR}/v90m_embed.h")
    # Build SpanDSP with -O2 and -ffp-contract=off (no FMA contraction keeps
    # -O2 IEEE-754 identical to -O0 while avoiding ~10x CPU overhead in Phase 3/4/DATA).
    set_source_files_properties(${V90MODEM_SPANDSP_SRCS} PROPERTIES COMPILE_OPTIONS "-O2;-ffp-contract=off")
    if(CMAKE_C_COMPILER_ID MATCHES "Clang")
        set_source_files_properties(spandsp/v34rx.c PROPERTIES COMPILE_OPTIONS "-O2;-DV34RX_WHOLE_FILE_OPTIMIZE;-ffp-contract=off")
    endif()
endif()

if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(v90modem PRIVATE Threads::Threads m)
endif()
