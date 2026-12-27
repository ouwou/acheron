# tests/tst_<name>.cpp with the program files it covers, built as Test<name>
function(add_unit_test name)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "LIBS;INCLUDES")
    qt_add_executable(Test${name} tests/tst_${name}.cpp ${ARG_UNPARSED_ARGUMENTS})
    target_link_libraries(Test${name} PRIVATE Qt::Core ${ARG_LIBS} Qt::Test)
    target_include_directories(Test${name} PRIVATE src ${ARG_INCLUDES})
    if("ffmpeg" IN_LIST ARG_LIBS)
        target_compile_definitions(Test${name} PRIVATE ACHERON_HAVE_FFMPEG)
    endif()
    add_test(NAME ${name}Tests COMMAND Test${name})
endfunction()

set(PROTO_SOURCES src/Proto/ProtoReader.cpp src/Proto/ProtoWriter.cpp src/Core/Logging.cpp)

add_unit_test(AutomaticGainControl src/Core/Audio/AutomaticGainControl.cpp)
add_unit_test(BasePopup src/UI/Dialogs/BasePopup.cpp src/UI/WindowPlacement.cpp LIBS Qt::Gui Qt::Widgets)
add_unit_test(Calls src/Core/Calls/CallStore.cpp src/Core/OrderedJson.cpp src/Core/Snowflake.cpp LIBS Qt::Gui Qt::Network)
add_unit_test(CallTiles src/UI/Call/CallTileModel.cpp src/Core/Snowflake.cpp)
add_unit_test(CdnUrls src/Discord/CdnUrls.cpp src/Core/Snowflake.cpp)
add_unit_test(DecodeDemand src/Core/Media/DecodeDemand.cpp)
add_unit_test(Embeds src/Discord/CdnUrls.cpp src/Core/Snowflake.cpp LIBS Qt::Gui)
add_unit_test(EmojiGrid
    src/UI/Emoji/EmojiGridView.cpp src/UI/Emoji/EmojiGlyphs.cpp src/UI/Emoji/EmojiPainting.cpp src/UI/Emoji/PaintedImages.cpp
    src/Core/ImageManager.cpp src/Core/AnimatedImageCache.cpp src/Core/ApngDecoder.cpp src/Core/LottieDecoder.cpp
    src/Core/ProxyConfig.cpp src/Core/Snowflake.cpp src/Core/Logging.cpp
    src/Core/Theme/Manager.cpp src/Core/Theme/Fonts.cpp src/Core/Theme/Stylesheet.cpp src/Core/Theme/Tokens.cpp src/Core/Theme/Icons.cpp
    resources.qrc
    LIBS Qt::Gui Qt::Widgets Qt::Network Qt::Svg)
add_unit_test(FavoriteGifs src/Core/Gifs/FavoriteGifRules.cpp src/UI/Gifs/GifMasonryLayout.cpp src/Discord/CdnUrls.cpp src/Core/Snowflake.cpp)
add_unit_test(Frecency src/Core/Emoji/FrecencyTracker.cpp)
add_unit_test(IdleMonitor src/Core/Presence/IdleMonitor.cpp LIBS ${IDLE_MONITOR_LIBS})
add_unit_test(Markdown src/Core/Markdown/Parser.cpp src/Core/Markdown/LinkTarget.cpp src/Core/Markdown/Surfaces.cpp src/Core/Emoji/UnicodeEmojiIndex.cpp src/Core/MessageTimeFormat.cpp src/Proto/UserSettings.cpp
    src/Core/EmojiSegmenter.cpp src/Core/Snowflake.cpp src/Core/Logging.cpp ${PROTO_SOURCES} resources.qrc INCLUDES vendor/emoji-segmenter)
add_unit_test(MentionSearch src/Core/MentionSearch.cpp resources.qrc)
add_unit_test(MentionText src/UI/Input/MentionText.cpp src/Core/Snowflake.cpp LIBS Qt::Gui)
add_unit_test(MessageQueue src/Discord/MessageQueue.cpp LIBS Qt::Network INCLUDES $<TARGET_PROPERTY:CURL::libcurl,INTERFACE_INCLUDE_DIRECTORIES>)
add_unit_test(MessageTimeFormat src/Core/MessageTimeFormat.cpp src/Proto/UserSettings.cpp src/Core/Snowflake.cpp ${PROTO_SOURCES})
add_unit_test(OrderedJson src/Core/OrderedJson.cpp src/Core/Snowflake.cpp src/Discord/ContextProperties.cpp)
add_unit_test(OwnStatus src/Core/Presence/OwnStatus.cpp src/Proto/UserSettings.cpp src/Core/OrderedJson.cpp src/Core/Snowflake.cpp ${PROTO_SOURCES} LIBS Qt::Network)
add_unit_test(PresenceManager src/Core/Presence/PresenceManager.cpp src/Core/Presence/ActivityFormat.cpp src/Core/Presence/OwnStatus.cpp src/Proto/UserSettings.cpp src/Core/OrderedJson.cpp src/Core/Snowflake.cpp src/Core/Logging.cpp ${PROTO_SOURCES} LIBS Qt::Gui Qt::Network)
add_unit_test(PlainToolTip LIBS Qt::Gui)
add_unit_test(Proto src/Proto/FrecencySettings.cpp ${PROTO_SOURCES})
add_unit_test(Proxy src/Core/ProxyConfig.cpp src/Core/ImageManager.cpp src/Core/Snowflake.cpp src/Core/Logging.cpp src/Discord/Voice/Socks5UdpAssociation.cpp
    LIBS Qt::Gui Qt::Widgets Qt::Network)
add_unit_test(RateLimiter)
add_unit_test(SingleInstance src/Core/SingleInstance.cpp src/Core/Logging.cpp LIBS Qt::Network)
add_unit_test(ServerOrder src/Core/ServerOrder.cpp src/Proto/UserSettings.cpp src/Core/Snowflake.cpp ${PROTO_SOURCES})
add_unit_test(SendQuality src/Core/Video/SendQuality.cpp src/Core/Video/SendRateController.cpp)
add_unit_test(Streams src/Core/Streams/StreamManager.cpp src/Core/Streams/StreamPreviews.cpp src/Discord/StreamKey.cpp
    src/Core/OrderedJson.cpp src/Core/Snowflake.cpp src/Core/Logging.cpp LIBS Qt::Gui Qt::Network)
add_unit_test(UnicodeEmoji src/Core/Emoji/UnicodeEmojiIndex.cpp src/Core/Logging.cpp resources.qrc)
add_unit_test(VoicePayloads src/Core/OrderedJson.cpp src/Core/Snowflake.cpp LIBS Qt::Network)
add_unit_test(VolumeCurve)

if(TARGET ffmpeg)
    add_unit_test(Apng src/Core/ApngDecoder.cpp LIBS Qt::Gui ffmpeg)
    add_unit_test(Clips src/Core/Media/ClipDecoder.cpp src/Core/Media/ClipPlayer.cpp src/Core/Media/RgbScaler.cpp LIBS Qt::Gui ffmpeg)
    add_unit_test(MediaInput src/Core/Media/RgbScaler.cpp src/Core/Media/InputConfinement.cpp src/Core/Logging.cpp LIBS Qt::Gui Qt::Network ffmpeg)
endif()

if(ENABLE_VOICE)
    add_unit_test(AudioPipeline src/Core/Audio/AudioPipeline.cpp src/Core/Audio/IAudioBackend.hpp src/Core/Audio/NoiseSuppressor.cpp src/Core/Audio/AutomaticGainControl.cpp
        src/Core/Audio/OpusDecoder.cpp src/Core/Audio/JitterBuffer.cpp src/Core/Audio/AudioMixer.cpp LIBS acheron_media)
    add_unit_test(BrowserHeaders src/Discord/HttpClient.cpp src/Discord/RequestWorker.cpp src/Discord/ContextProperties.cpp LIBS acheron_media)
    add_unit_test(Sounds src/Core/Audio/Sounds.cpp src/Core/Audio/MiniaudioImpl.cpp sounds.qrc INCLUDES vendor/miniaudio)

    set(MEDIA_TESTS OpusEncoder Rtp SinkWants UdpTransport VoiceClient)
    if(ACHERON_HAVE_VIDEO)
        list(APPEND MEDIA_TESTS CameraCapture H264Sps LoopbackCapture PlayedSoundRemover RtpVideo SendSideEstimator VideoDecode VideoEncode VideoSend VideoSurface)
        if(UNIX AND NOT APPLE)
            list(APPEND MEDIA_TESTS PortalCapture X11Capture)
        endif()
    endif()
    foreach(name ${MEDIA_TESTS})
        add_unit_test(${name} LIBS acheron_media)
    endforeach()
    if(ACHERON_HAVE_VIDEO)
        target_compile_definitions(TestVoiceClient PRIVATE ACHERON_HAVE_VIDEO)
    endif()
endif()
