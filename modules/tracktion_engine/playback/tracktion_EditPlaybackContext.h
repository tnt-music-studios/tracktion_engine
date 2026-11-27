/*
    ,--.                     ,--.     ,--.  ,--.
  ,-'  '-.,--.--.,--,--.,---.|  |,-.,-'  '-.`--' ,---. ,--,--,      Copyright 2024
  '-.  .-'|  .--' ,-.  | .--'|     /'-.  .-',--.| .-. ||      \   Tracktion Software
    |  |  |  |  \ '-'  \ `--.|  \  \  |  |  |  |' '-' '|  ||  |       Corporation
    `---' `--'   `--`--'`---'`--'`--' `---' `--' `---' `--''--'    www.tracktion.com

    Tracktion Engine uses a GPL/commercial licence - see LICENCE.md for details.
*/

namespace tracktion::inline engine {

struct CreateNodeParams;

//==========================================================================
//==========================================================================
class EditPlaybackContext
{
public:
    EditPlaybackContext (TransportControl&);
    ~EditPlaybackContext();

    void removeInstanceForDevice (InputDevice&);

    /** Note this doesn't check for device enablement */
    void addWaveInputDeviceInstance (InputDevice&);
    void addMidiInputDeviceInstance (InputDevice&);

    void clearNodes();
    void createPlayAudioNodes (TimePosition startTime);
    void createPlayAudioNodesIfNeeded (TimePosition startTime);
    void reallocate();

    /** Sets a callback used to add an additional final Node to each output device's chain
        when the playback graph is (re)built. See CreateNodeParams::insertOptionalLastStageNodeForDevice.
        The callback is applied on the next graph build, so call reallocate()/Edit::restartPlayback()
        afterwards to apply it. As the context is recreated each time it's allocated, clients should
        set it through TransportControl::setInsertOptionalLastStageNodeForDeviceCallback(), which
        hands it to every new context.
    */
    void setInsertOptionalLastStageNodeForDeviceCallback (std::function<std::unique_ptr<graph::Node> (OutputDevice&,
                                                                                                      const CreateNodeParams&,
                                                                                                      std::unique_ptr<graph::Node>)>);

    /** Returns true if a playback graph is currently allocated. */
    bool isPlaybackGraphAllocated() const       { return isAllocated; }

    // Prepares the graph but doesn't actually start the playhead
    void prepareForPlaying (TimePosition startTime);
    void prepareForRecording (TimePosition startTime, TimePosition punchIn);

    // Plays this context in sync with another context
    void syncToContext (EditPlaybackContext* contextToSyncTo, TimePosition previousBarTime, TimeDuration syncInterval);

    tl::expected<Clip::Array, juce::String> stopRecording (InputDeviceInstance&, bool discardRecordings);
    tl::expected<Clip::Array, juce::String> stopRecording (TimePosition unloopedEnd, bool discardRecordings);
    juce::Result applyRetrospectiveRecord (juce::Array<Clip*>* clipsCreated = nullptr, bool armedOnly = false);

    juce::Array<InputDeviceInstance*> getAllInputs();
    InputDeviceInstance* getInputFor (InputDevice*) const;
    OutputDeviceInstance* getOutputFor (OutputDevice*) const;

    Edit& edit;
    TransportControl& transport;
    LevelMeasurer masterLevels;
    MidiNoteDispatcher midiDispatcher;

    /** Releases and then optionally reallocates the context's device list safely. */
    struct ScopedDeviceListReleaser
    {
        ScopedDeviceListReleaser (EditPlaybackContext&, bool reallocate);
        ~ScopedDeviceListReleaser();

        EditPlaybackContext& owner;
        const bool shouldReallocate;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ScopedDeviceListReleaser)
    };

    //==============================================================================
    /**
        Used to temporarily reduce the process priority if a long operation like a file save is taking place.
        You shouldn't need to use this in normal use.
    */
    struct RealtimePriorityDisabler
    {
        RealtimePriorityDisabler (Engine&);
        ~RealtimePriorityDisabler();

        Engine& engine;
    };

    //==============================================================================
    // These methods deal directly with the playhead so won't have any latency induced by syncing to the messaged thread.
    bool isPlaying() const;
    bool isLooping() const;
    bool isDragging() const;

    TimePosition getPosition() const;
    TimePosition getUnloopedPosition() const;
    TimeRange getLoopTimes() const;

    /** Returns the overall latency of the currently prepared graph. */
    int getLatencySamples() const;
    TimePosition getAudibleTimelineTime();

    /** The audible time of the most recently rendered piece of a block, paired with the
        steady-clock instant its first sample is heard.

        The playback graph's root node writes one of these per piece it renders (a block is
        split at loop wraps and tempo changes), on the audio thread. Until the first piece, it
        holds the transport position the context was created at, not advancing.
    */
    struct AudibleTime
    {
        /** Audible timeline position of the piece's first output sample. */
        TimePosition time;

        /** When that sample is heard: the device callback's entry, plus the piece's offset into
            the callback, plus the device's reported output latency. */
        std::chrono::steady_clock::time_point heardAt;

        /** The piece's length on the timeline. */
        TimeDuration extent;

        /** Where the current run started: linearTime of its first advancing piece. While nothing
            advances it is the last run's. */
        TimePosition runFrom;

        /** True when the playhead advanced through this piece; false while stopped and while
            the audible time holds during the latency countdown after a jump. */
        bool advancing = false;

        /** Count of pieces that did not continue their predecessor's on the unlooped axis:
            seeks, tempo remaps, device restarts, and a loop engaged, moved or released
            in a way that re-seats the play head. A loop wrap continues. */
        uint32_t discontinuities = 0;

        /** The piece's position on the play head's unlooped axis, which runs on through every loop
            wrap. It equals time until a loop wraps; folded into loop it is time. */
        TimePosition linearTime;

        /** The loop the piece was rendered under, or nullopt when the play head was not looping
            (rolling in to a loop counts as not looping: nothing wraps yet). Never empty: an empty
            range is no loop. */
        std::optional<TimeRange> loop;

        /** Timeline seconds per heard second in this piece. */
        double rate = 1.0;
    };

    /** Returns the most recently published AudibleTime. Retries only across an in-flight
        audio-thread write; never blocks on a lock and never allocates. */
    AudibleTime getAudibleTime() const;
    double getSampleRate() const;
    void updateNumCPUs();

    /** This will increase/decrease playback speed by resampling, pitching the output up or down. */
    void setSpeedCompensation (double plusOrMinus);

    /** This will increase/decrease playback speed by changing the tempo, maintaining pitch where possible. */
    void setTempoAdjustment (double plusOrMinusProportion);

    /** Posts a transport position change.
        Using the second parameter it's possible to delay position changes in order to quantise them to some musical sense.
        Pending changes will be cancelled automatically if:
        - The transport is stopped
        - The playhead reaches the end of a loop position
        - The playhead passes the jump position

        @param positionToJumpTo The position to jump to
        @param whenToJump       The position the playhead should be at when performing the jump
    */
    void postPosition (TimePosition positionToJumpTo, std::optional<TimePosition> whenToJump = {});

    /** Returns a position posted to be taken at the next block and not yet taken. A position
        posted for a later time is not returned. */
    std::optional<TimePosition> getPendingPositionChange() const;

    /** Returns where the play head rests: its position when stopped, and the end of the block
        in flight when a stop has been requested and not yet taken. nullopt while it plays on. */
    std::optional<TimePosition> getRestPosition() const;

    /** Posts a position before the loop's start for the playhead to roll in to the loop from.
        Like postPosition, it's dispatched at the start of the next block, so posting it before
        postPlay() means playback starts from it.
    */
    void postRollInToLoop (TimePosition rollInStart);

    void stop();

    /** Posts a transport position change so play can be synconrised with the next block. */
    void postPlay();
    /** Returns true if a play message has been posted but not dispatched. */
    bool isPlayPending() const;

    /** Returns the last reference sample position and the edit time and beat that it corresponded to. */
    std::optional<SyncPoint> getSyncPoint() const;

    TimePosition globalStreamTimeToEditTime (double) const;
    TimePosition globalStreamTimeToEditTimeUnlooped (double) const;
    void resyncToGlobalStreamTime (juce::Range<double>, double sampleRate);

    /** @internal. Will be removed in a future release. */
    tracktion::graph::PlayHead* getNodePlayHead() const;

    /** @internal */
    void blockUntilSyncPointChange();

    /** @see tracktion::graph::ThreadPoolStrategy */
    static void setThreadPoolStrategy (int);
    /** @see tracktion::graph::ThreadPoolStrategy */
    static int getThreadPoolStrategy();

    /** Enables reusing of audio buffers during graph processing
        which may reduce the memory use at the cost of some additional overhead.
    */
    static void enablePooledMemory (bool);

    /** Enables reusing of audio buffers during graph processing
        which may reduce the memory use at the cost of some additional overhead.
        N.B. This is different from enablePooledMemory.
    */
    static void enableNodeMemorySharing (bool);

    /** Enables using AudioWorkgroups.
        Currently experimental and only on macOS.
    */
    static void enableAudioWorkgroup (bool);

    /** @internal */
    int getNumActivelyRecordingDevices() const;
    /** @internal */
    void incrementNumActivelyRecordingDevices();
    /** @internal */
    void decrementNumActivelyRecordingDevices();

private:
    bool isAllocated = false;

    std::function<std::unique_ptr<graph::Node> (OutputDevice&,
                                                const CreateNodeParams&,
                                                std::unique_ptr<graph::Node>)> insertOptionalLastStageNodeForDeviceCallback;

    struct ProcessPriorityBooster
    {
        ProcessPriorityBooster (Engine& engine);
        ~ProcessPriorityBooster();

        Engine& engine;
    };

    std::unique_ptr<ProcessPriorityBooster> priorityBooster;

    juce::OwnedArray<InputDeviceInstance> waveInputs, midiInputs;
    juce::OwnedArray<WaveOutputDeviceInstance> waveOutputs;
    juce::OwnedArray<MidiOutputDeviceInstance> midiOutputs;

    void releaseDeviceList();
    void rebuildDeviceList();

    void prepareOutputDevices (TimePosition start);
    juce::Result startRecording (TimePosition start, TimePosition punchIn);
    void startPlaying (TimePosition start);

    friend class DeviceManager;

    juce::WeakReference<EditPlaybackContext> contextToSyncTo;
    TimePosition previousBarTime;
    TimeDuration syncInterval;
    bool hasSynced = false;
    double lastStreamPos = 0;

    struct ContextSyncroniser;
    std::unique_ptr<ContextSyncroniser> contextSyncroniser;

    struct NodePlaybackContext;
    std::unique_ptr<NodePlaybackContext> nodePlaybackContext;

    juce::WeakReference<EditPlaybackContext> nodeContextToSyncTo;
    std::atomic<double> audiblePlaybackTime { 0.0 };
    crill::seqlock_object<AudibleTime> audibleTime;  // audio-write (the root node), any-read
    std::atomic<int> activelyRecordingInputDevices { 0 };

    void createNode();
    void nextBlockStarted();
    void fillNextNodeBlock (float* const* allChannels, int numChannels, int numSamples,
                            std::chrono::steady_clock::time_point heardAtBlockStart);

    JUCE_DECLARE_WEAK_REFERENCEABLE (EditPlaybackContext)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (EditPlaybackContext)
};

//==============================================================================
//==============================================================================
/** @internal */
namespace detail
{
    /** @internal */
    struct ScopedActiveRecordingDevice
    {
        ScopedActiveRecordingDevice (EditPlaybackContext& e) : epc (e)
        {
            epc.incrementNumActivelyRecordingDevices();
        }

        ~ScopedActiveRecordingDevice()
        {
            epc.decrementNumActivelyRecordingDevices();
        }

        EditPlaybackContext& epc;
    };
}

} // namespace tracktion::inline engine
