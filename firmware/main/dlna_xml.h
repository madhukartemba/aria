#pragma once

// UPnP service descriptions (SCPD) for the MediaRenderer's three services.

#define SCPD_HEAD "<?xml version=\"1.0\" encoding=\"utf-8\"?>" \
    "<scpd xmlns=\"urn:schemas-upnp-org:service-1-0\">" \
    "<specVersion><major>1</major><minor>0</minor></specVersion>"
#define SCPD_TAIL "</scpd>"

#define ARG(n, dir, v) "<argument><name>" n "</name><direction>" dir "</direction>" \
    "<relatedStateVariable>" v "</relatedStateVariable></argument>"
#define IN(n, v)  ARG(n, "in", v)
#define OUT(n, v) ARG(n, "out", v)
#define ACTION(n, args) "<action><name>" n "</name><argumentList>" args "</argumentList></action>"
#define VAR(n, t)    "<stateVariable sendEvents=\"no\"><name>" n "</name><dataType>" t "</dataType></stateVariable>"
#define EVAR(n, t)   "<stateVariable sendEvents=\"yes\"><name>" n "</name><dataType>" t "</dataType></stateVariable>"
#define LVAR(n, t, list) "<stateVariable sendEvents=\"no\"><name>" n "</name><dataType>" t "</dataType>" \
    "<allowedValueList>" list "</allowedValueList></stateVariable>"
#define V(x) "<allowedValue>" x "</allowedValue>"
#define IID IN("InstanceID", "A_ARG_TYPE_InstanceID")

static const char AVT_SCPD[] = SCPD_HEAD
    "<actionList>"
    ACTION("SetAVTransportURI", IID IN("CurrentURI", "AVTransportURI")
           IN("CurrentURIMetaData", "AVTransportURIMetaData"))
    ACTION("SetNextAVTransportURI", IID IN("NextURI", "NextAVTransportURI")
           IN("NextURIMetaData", "NextAVTransportURIMetaData"))
    ACTION("GetMediaInfo", IID OUT("NrTracks", "NumberOfTracks")
           OUT("MediaDuration", "CurrentMediaDuration") OUT("CurrentURI", "AVTransportURI")
           OUT("CurrentURIMetaData", "AVTransportURIMetaData") OUT("NextURI", "NextAVTransportURI")
           OUT("NextURIMetaData", "NextAVTransportURIMetaData") OUT("PlayMedium", "PlaybackStorageMedium")
           OUT("RecordMedium", "RecordStorageMedium") OUT("WriteStatus", "RecordMediumWriteStatus"))
    ACTION("GetTransportInfo", IID OUT("CurrentTransportState", "TransportState")
           OUT("CurrentTransportStatus", "TransportStatus") OUT("CurrentSpeed", "TransportPlaySpeed"))
    ACTION("GetPositionInfo", IID OUT("Track", "CurrentTrack")
           OUT("TrackDuration", "CurrentTrackDuration") OUT("TrackMetaData", "CurrentTrackMetaData")
           OUT("TrackURI", "CurrentTrackURI") OUT("RelTime", "RelativeTimePosition")
           OUT("AbsTime", "AbsoluteTimePosition") OUT("RelCount", "RelativeCounterPosition")
           OUT("AbsCount", "AbsoluteCounterPosition"))
    ACTION("GetDeviceCapabilities", IID OUT("PlayMedia", "PossiblePlaybackStorageMedia")
           OUT("RecMedia", "PossibleRecordStorageMedia") OUT("RecQualityModes", "PossibleRecordQualityModes"))
    ACTION("GetTransportSettings", IID OUT("PlayMode", "CurrentPlayMode")
           OUT("RecQualityMode", "CurrentRecordQualityMode"))
    ACTION("Stop", IID)
    ACTION("Play", IID IN("Speed", "TransportPlaySpeed"))
    ACTION("Pause", IID)
    ACTION("Seek", IID IN("Unit", "A_ARG_TYPE_SeekMode") IN("Target", "A_ARG_TYPE_SeekTarget"))
    ACTION("Next", IID)
    ACTION("Previous", IID)
    ACTION("GetCurrentTransportActions", IID OUT("Actions", "CurrentTransportActions"))
    "</actionList><serviceStateTable>"
    LVAR("TransportState", "string", V("STOPPED") V("PLAYING") V("TRANSITIONING")
         V("PAUSED_PLAYBACK") V("NO_MEDIA_PRESENT"))
    LVAR("TransportStatus", "string", V("OK") V("ERROR_OCCURRED"))
    LVAR("PlaybackStorageMedium", "string", V("NONE") V("NETWORK"))
    LVAR("RecordStorageMedium", "string", V("NOT_IMPLEMENTED"))
    VAR("PossiblePlaybackStorageMedia", "string")
    VAR("PossibleRecordStorageMedia", "string")
    LVAR("CurrentPlayMode", "string", V("NORMAL"))
    LVAR("TransportPlaySpeed", "string", V("1"))
    LVAR("RecordMediumWriteStatus", "string", V("NOT_IMPLEMENTED"))
    LVAR("CurrentRecordQualityMode", "string", V("NOT_IMPLEMENTED"))
    VAR("PossibleRecordQualityModes", "string")
    VAR("NumberOfTracks", "ui4")
    VAR("CurrentTrack", "ui4")
    VAR("CurrentTrackDuration", "string")
    VAR("CurrentMediaDuration", "string")
    VAR("CurrentTrackMetaData", "string")
    VAR("CurrentTrackURI", "string")
    VAR("AVTransportURI", "string")
    VAR("AVTransportURIMetaData", "string")
    VAR("NextAVTransportURI", "string")
    VAR("NextAVTransportURIMetaData", "string")
    VAR("RelativeTimePosition", "string")
    VAR("AbsoluteTimePosition", "string")
    VAR("RelativeCounterPosition", "i4")
    VAR("AbsoluteCounterPosition", "i4")
    VAR("CurrentTransportActions", "string")
    EVAR("LastChange", "string")
    LVAR("A_ARG_TYPE_SeekMode", "string", V("REL_TIME") V("ABS_TIME"))
    VAR("A_ARG_TYPE_SeekTarget", "string")
    VAR("A_ARG_TYPE_InstanceID", "ui4")
    "</serviceStateTable>" SCPD_TAIL;

static const char RC_SCPD[] = SCPD_HEAD
    "<actionList>"
    ACTION("ListPresets", IID OUT("CurrentPresetNameList", "PresetNameList"))
    ACTION("SelectPreset", IID IN("PresetName", "A_ARG_TYPE_PresetName"))
    ACTION("GetMute", IID IN("Channel", "A_ARG_TYPE_Channel") OUT("CurrentMute", "Mute"))
    ACTION("SetMute", IID IN("Channel", "A_ARG_TYPE_Channel") IN("DesiredMute", "Mute"))
    ACTION("GetVolume", IID IN("Channel", "A_ARG_TYPE_Channel") OUT("CurrentVolume", "Volume"))
    ACTION("SetVolume", IID IN("Channel", "A_ARG_TYPE_Channel") IN("DesiredVolume", "Volume"))
    "</actionList><serviceStateTable>"
    EVAR("LastChange", "string")
    VAR("PresetNameList", "string")
    VAR("Mute", "boolean")
    "<stateVariable sendEvents=\"no\"><name>Volume</name><dataType>ui2</dataType>"
    "<allowedValueRange><minimum>0</minimum><maximum>100</maximum><step>1</step></allowedValueRange>"
    "</stateVariable>"
    LVAR("A_ARG_TYPE_Channel", "string", V("Master"))
    VAR("A_ARG_TYPE_InstanceID", "ui4")
    LVAR("A_ARG_TYPE_PresetName", "string", V("FactoryDefaults"))
    "</serviceStateTable>" SCPD_TAIL;

static const char CM_SCPD[] = SCPD_HEAD
    "<actionList>"
    ACTION("GetProtocolInfo", OUT("Source", "SourceProtocolInfo") OUT("Sink", "SinkProtocolInfo"))
    ACTION("GetCurrentConnectionIDs", OUT("ConnectionIDs", "CurrentConnectionIDs"))
    ACTION("GetCurrentConnectionInfo", IN("ConnectionID", "A_ARG_TYPE_ConnectionID")
           OUT("RcsID", "A_ARG_TYPE_RcsID") OUT("AVTransportID", "A_ARG_TYPE_AVTransportID")
           OUT("ProtocolInfo", "A_ARG_TYPE_ProtocolInfo")
           OUT("PeerConnectionManager", "A_ARG_TYPE_ConnectionManager")
           OUT("PeerConnectionID", "A_ARG_TYPE_ConnectionID") OUT("Direction", "A_ARG_TYPE_Direction")
           OUT("Status", "A_ARG_TYPE_ConnectionStatus"))
    "</actionList><serviceStateTable>"
    EVAR("SourceProtocolInfo", "string")
    EVAR("SinkProtocolInfo", "string")
    EVAR("CurrentConnectionIDs", "string")
    LVAR("A_ARG_TYPE_ConnectionStatus", "string", V("OK") V("ContentFormatMismatch")
         V("InsufficientBandwidth") V("UnreliableChannel") V("Unknown"))
    VAR("A_ARG_TYPE_ConnectionManager", "string")
    LVAR("A_ARG_TYPE_Direction", "string", V("Input") V("Output"))
    VAR("A_ARG_TYPE_ProtocolInfo", "string")
    VAR("A_ARG_TYPE_ConnectionID", "i4")
    VAR("A_ARG_TYPE_AVTransportID", "i4")
    VAR("A_ARG_TYPE_RcsID", "i4")
    "</serviceStateTable>" SCPD_TAIL;

// What this renderer accepts (ConnectionManager SinkProtocolInfo).
static const char SINK_PROTOCOLS[] =
    "http-get:*:audio/mpeg:*,"
    "http-get:*:audio/mp3:*,"
    "http-get:*:audio/mp4:*,"
    "http-get:*:audio/x-m4a:*,"
    "http-get:*:audio/aac:*,"
    "http-get:*:audio/aacp:*,"
    "http-get:*:audio/x-aac:*,"
    "http-get:*:audio/flac:*,"
    "http-get:*:audio/x-flac:*,"
    "http-get:*:audio/wav:*,"
    "http-get:*:audio/x-wav:*,"
    "http-get:*:audio/ogg:*,"
    "http-get:*:audio/x-ogg:*,"
    "http-get:*:application/ogg:*,"
    "http-get:*:audio/L16;rate=44100;channels=2:*,"
    "http-get:*:audio/L16;rate=48000;channels=2:*,"
    "http-get:*:audio/L16;rate=44100;channels=1:*,"
    "http-get:*:audio/L16;rate=48000;channels=1:*";
