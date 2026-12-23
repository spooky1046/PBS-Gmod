#include "engine.h"
#include "filters.h"
#include "coords.h"

#include <miniaudio.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace pbs
{
    enum class CommandType : uint8_t
    {
        Play,
        Update,
        Stop,
        StopAll,
        Listener,
        Settings,
        Pause,
        Ring,
        Bodies,
        SoundMap,
        Spoil,   // tests only (SpoilVoiceForTest)
    };

    struct Engine::Command
    {
        CommandType type = CommandType::Play;
        uint32_t slot = 0;
        uint16_t generation = 0;

        PlayParams play;
        const SoundData* data = nullptr;
        DirectPath path;          // occlusion estimate at the start
        bool hasPath = false;

        Vec3 position, velocity;
        float volume = 1.0f, pitch = 1.0f;
        float fadeSeconds = 0.0f;
        bool stopNow = false;     // Stop: a steal, faded at once (no speed-of-sound hold)
        bool keepMotion = false;  // Update: position or velocity was not finite: keep the last ones
        bool keepVolume = false;  // Update: volume was not finite
        bool keepPitch = false;   // Update: pitch was not finite

        ListenerState listener;
        EngineSettings settings;
        bool paused = false;
        bool inWater = false;     // Play/Update: the sound; Listener: the listener
        float ring = 0.0f;
        float ringTone = 1.0f;
        DeafParams deaf;
        bool deafEnd = false;   // Ring: end the deafness over deaf.recovery seconds
        Body bodies[ 24 ];
        int bodyCount = 0;

        soundmap::Propagation prop;   // Play: the sound's travel at its start (hasProp)
        bool hasProp = false;
        bool awaitProp = false;       // Play: in another room, its travel comes from the occlusion thread
        const RegionAcoustic* regions = nullptr;   // SoundMap: the new room table (null: none)
        int regionCount = 0;
    };

    struct Engine::Voice
    {
        // What a voice sends to a room's reverb: its level and its tone (as DesignThreeBand's), eased
        // from block to block.
        struct SendTone
        {
            Shelf low[ 2 ], high[ 2 ];
            float gain = -1.0f;       // below 0: not started, the first block starts at its level
            float lowDb = 0.0f, highDb = 0.0f;
            void Start( float at )
            {
                for ( Shelf& f : low ) f.Reset();
                for ( Shelf& f : high ) f.Reset();
                gain = at;
                lowDb = highDb = 0.0f;
            }
        };

        // Created once at Init and reused, so the audio thread never allocates.
        IPLDirectEffect direct = nullptr;
        IPLBinauralEffect binaural = nullptr;
        IPLAudioBuffer in{};          // mono
        IPLAudioBuffer directOut{};   // mono
        IPLAudioBuffer out{};         // stereo

        bool active = false;
        uint16_t generation = 0;
        uint32_t slot = 0;
        const SoundData* data = nullptr;
        PlayParams params;
        Vec3 position, velocity;
        float volume = 1.0f, pitch = 1.0f;

        double cursor = 0.0;          // read position in source frames
        int joinLeft = 0;             // started partway into its file: samples of its fade-in left
        int64_t delaySamples = 0;     // speed-of-sound delay still to wait
        bool sourceEnded = false;
        int tailBlocks = 0;           // blocks to keep running after the source ended
        float fadeGain = 1.0f;
        float fadeStep = 0.0f;        // per block, > 0 while stopping
        int fadeFlush = 0;            // > 0: the fade reached 0; blocks left on silence before release
        bool stopPending = false;     // a stop on its way from the source at the speed of sound
        int64_t stopHold = 0;         // samples until it arrives
        float stopFade = 0.0f;        // its fade (s) once it has
        float appliedGain = -1.0f;    // gain at the end of the last block (< 0: not started)
        DirectPath pathTarget;        // occlusion/transmission: latest result
        DirectPath pathApplied;       // what is applied, eased towards the target
        bool usePath = false;
        bool primeDirect = false;     // run the direct effect once on silence before the first block
        float appliedSend = -1.0f;    // reverb send at the end of the last block
        int reverbSpot = -2;          // reverb spot it feeds (-1: the shared reverb, -2: not chosen yet)
        Shelf toneLow, toneHigh;      // the sound's own tone (impacts), on the mono input
        Shelf toneDirect;             // a gun that points away: only what comes straight from it
        Shelf tilt[ 2 ];              // above/below emphasis, per ear
        Shelf medium;                 // water and closed vehicles
        float mediumDb = 0.0f, mediumHighDb = 0.0f, mediumLogHz = 0.0f;   // ... what is applied, eased (mediumLogHz 0: not started)
        float awayMix = 0.5f;         // '>' files: how much of the right (going away) channel, eased
        float outsideMs = 0.0f;       // how long the sound or you have been outside the sound map
        Bell ground;                  // ground effect dip
        Shelf bodyShelf;              // people and NPCs in the way
        float bodyDb = 0.0f;          // eased
        float appliedFar = -1.0f;     // far echo send, ramped
        Vec3 bendDir;                 // where the bent part comes from (unit, eased)
        float bendWeight = 0.0f;      // how much of the sound comes that way (eased)
        bool inWater = false;
        float appliedEar[ 2 ] = { -1.0f, -1.0f };   // left/right emphasis gains at the end of the last block

        // Pathing: the blocked part of the sound, heard along its path around obstacles.
        IPLPathEffect path = nullptr;
        IPLAudioBuffer pathIn{};      // mono
        IPLAudioBuffer pathOut{};     // stereo
        float pathSh[ 4 ] = { 0, 0, 0, 0 };
        float appliedPathGain = 0.0f;

        // PBS 2, the sound map: the sound's travel through the rooms (the latest from the
        // occlusion thread), its ways through the openings, heard from where they come into your
        // room, and what it sends to the room reverbs.
        soundmap::Propagation prop;
        bool hasProp = false;
        float wayAmp[ 3 ] = { 0, 0, 0 };   // per band, eased
        float wallSend[ 3 ] = {};          // what comes through the walls and rings in your room, per band (eased)
        float wallAmp[ 2 ][ 3 ] = {};      // the same for the walls between: the next room's ringing, and a step's thump
        bool awaitPath = false;       // started behind something: waits for the occlusion thread's first result
        bool awaitProp = false;       // started in another room: waits for its first travel through the rooms
        bool elsewhere = false;       // ... which hasn't come yet
        int awaitBlocks = 0;
        float wayLowDb = 0.0f, wayHighDb = 0.0f;   // the last block's: they go along with the gain
        Shelf wayLow[ 2 ], wayHigh[ 2 ];   // its tone (Steam Audio's EQ bands sit at 800 Hz and 8 kHz, ours between 400 / 2500 / 10000 Hz)
        SendTone ownSend;             // to your room's reverb
        SendTone nearSend;            // to the next room's reverb
        int ownBus = -1, nearBus = -1;   // the reverbs those two go to (RegionAcoustic::bus)
        // Round 11, stage 4: one coherent direction per sound. The dry sound (line of sight,
        // through the wall, the bend, every way) is rendered once from one eased world-space
        // direction instead of a separate straight and way render.
        Vec3 dirWorld;                // the eased world-space direction (unit; zero until the first block)
        int primEntry = -1;           // the entry opening used for air absorption and tone (hysteresis)
        float primChallengeMs = 0.0f; // how long a louder entry has challenged primEntry
        EarlyVoice early;             // its first bounces off the walls (beta10)
        bool earlyUsed = false;       // ... have run for this sound
        int earlyTail = 0;            // blocks since the sound itself ended (it stays until they are out)
        // What its room takes over of it (distance.h, ShareWithRoom), all eased over 0.3 s.
        float farShare = 0.0f;        // of its own energy, the part the room gets (0..1)
        float farDry = 1.0f;          // what the sound itself keeps (amplitude)
        float farBounce = 1.0f;       // and its first bounces
        float farGive = -1.0f;        // from the bounces as they play to what the room gets of them, at the end of the last block (< 0: not started)
    };

    // A room's reverb (PBS 2): rings for one room of the sound map. Your own room is heard all
    // round you, another room from the opening its sound comes in by.
    struct Engine::RoomBus
    {
        RoomReverb reverb;
        int region = -1;              // -1: free
        std::vector<float> send;      // mono, this block
        bool fed = false;             // something was sent this block
        int idle = 0;                 // blocks since it was last fed
        float asked = 0.0f;           // the sends' energy this block (gains only)
        float loud = 0.0f;            // the same, leaky (tau 200 ms): the quietest gives its place to a louder room
        Vec3 from;                    // the opening it is heard from (Source units)
        float area = 1.0f;            // m^2
        float fromWeight = 0.0f;      // the loudest send this block decides the opening
        bool hasFrom = false;
        // Round 11 (directions): `from` follows the energy-weighted opening of everything feeding the
        // bus over ~200 ms, eased like a voice's direction, not the loudest voice of each block.
        Vec3 fromAcc;                 // this block: opening points x send energy
        float fromAccWeight = 0.0f;
        Vec3 fromAvg;                 // the same, leaky (tau 200 ms)
        float fromAvgWeight = 0.0f;
        float own = -1.0f;            // 1: all round you, 0: from the opening (eased; < 0: not started)
        float appliedGain = -1.0f;    // from the opening: its level
        bool retiring = false;        // a retiring bus (round 11): a room's tail that gave its bus away, fading out
        float retireGain = 1.0f;      // its fade, 1 .. 0
        IPLBinauralEffect binaural = nullptr;
        IPLAudioBuffer mono{}, out{};
        std::vector<float> wetL, wetR;
        EarsAlike ears;               // your own room, all round you: your two ears' bass (filters.h)
    };

    struct Engine::Device
    {
        ma_device device{};
        bool initialised = false;
    };

    namespace
    {
        void DataCallback( ma_device* device, void* output, const void*, ma_uint32 frames )
        {
            static_cast<Engine*>( device->pUserData )->Render( static_cast<float*>( output ), int( frames ) );
        }

        void NotificationCallback( const ma_device_notification* notification )
        {
            static_cast<Engine*>( notification->pDevice->pUserData )->OnDeviceNotification( int( notification->type ) );
        }

        constexpr int kTailBlocks = 4;   // ~20 ms for the HRTF filters to ring out

        // The fade-in of a voice that starts partway into its file (5 ms), so it doesn't click.
        int JoinSamples( int sampleRate ) { return std::max( 1, sampleRate / 200 ); }

        // Round 14: one NaN or infinity from Lua (a bone or attachment position, a CalcView origin)
        // used to poison a voice slot and the room reverb for good. Everything that comes in is
        // checked here, at the boundary.
        bool Finite( float f ) { return std::isfinite( f ); }
        bool Finite( Vec3 v ) { return std::isfinite( v.x ) && std::isfinite( v.y ) && std::isfinite( v.z ); }
        bool Finite( const PlayParams& p )
        {
            return Finite( p.position ) && Finite( p.velocity ) && Finite( p.attachOffset ) && Finite( p.volume ) && Finite( p.pitch ) &&
                   Finite( p.lowShelfDb ) && Finite( p.highShelfDb ) && Finite( p.reverbSend ) && Finite( p.roomSend ) && Finite( p.directHighDb ) && Finite( p.groundDipDb ) && Finite( p.tailGateDb ) && Finite( p.startSeconds );
        }
        bool Finite( const ListenerState& l ) { return Finite( l.position ) && Finite( l.forward ) && Finite( l.up ) && Finite( l.velocity ); }
        bool Finite( const Body& b ) { return Finite( b.bottom ) && Finite( b.top ) && Finite( b.radius ); }
        bool AllFinite( const float* x, int n )
        {
            for ( int i = 0; i < n; i++ )
                if ( !std::isfinite( x[ i ] ) ) return false;
            return true;
        }

        // Commands that only carry the latest state: the next one replaces them.
        bool Superseded( CommandType t ) { return t == CommandType::Update || t == CommandType::Listener || t == CommandType::Bodies; }
        // Commands that must arrive: a lost one leaves a loop playing for good, or the old room table
        // or settings in use (round 14). They wait on the game thread when the queue is full.
        bool MustArrive( CommandType t )
        {
            return t == CommandType::Stop || t == CommandType::StopAll || t == CommandType::SoundMap || t == CommandType::Settings ||
                   t == CommandType::Pause || t == CommandType::Ring;
        }

        // Hearing during a deafness, t seconds after the blast: the bang itself is heard for
        // 0.15 s, hearing goes in 0.05 s, stays gone for `silence`, then comes back over
        // `recovery`, the bass in 60 % of that time, the treble last (temporary hearing loss
        // hits the highs most and they recover last). In dB the loss shrinks fast at first and
        // slowly at the end. Gains are linear; tone 0..1.
        constexpr double kDeafOnset = 0.15, kDeafFall = 0.05;
        struct HearingNow { float low = 1.0f, high = 1.0f, tone = 0.0f; bool done = false; };
        HearingNow HearingAt( double t, const DeafParams& d )
        {
            HearingNow h;
            const float floorDb = -70.0f * std::clamp( d.depth, 0.0f, 1.0f );
            auto gain = []( float db ) { return std::pow( 10.0f, db / 20.0f ); };
            if ( t < kDeafOnset ) return h;
            t -= kDeafOnset;
            if ( t < kDeafFall )
            {
                const float x = float( t / kDeafFall );
                h.low = h.high = gain( floorDb * x );
                h.tone = x;
                return h;
            }
            t -= kDeafFall;
            if ( t < d.silence )
            {
                h.low = h.high = gain( floorDb );
                h.tone = 1.0f;
                return h;
            }
            t -= d.silence;
            const double r = std::max( 0.05, double( d.recovery ) );
            if ( t >= r )
            {
                h.done = true;
                return h;
            }
            const float xl = float( std::min( 1.0, t / ( 0.6 * r ) ) ), xh = float( t / r );
            h.low = gain( floorDb * ( 1.0f - xl ) * ( 1.0f - xl ) );
            h.high = gain( floorDb * ( 1.0f - xh ) * ( 1.0f - xh ) );
            h.tone = ( 1.0f - xh ) * ( 1.0f - xh );
            return h;
        }
        constexpr float kLowShelfHz = 200.0f, kHighShelfHz = 3500.0f;
        constexpr float kOtherRoomsBase = 1.41f;   // +3 dB: from other rooms "too quiet" (drop 9)

        // A 3-band tone (gains at 400 Hz, 2.5 kHz, 10 kHz) as an overall gain, a low shelf at 1 kHz
        // and a high shelf at 5 kHz (one-pole, Shelf), each run twice at half its dB: once can't tilt
        // by more than about 12 dB between two bands, and a shut door or two walls take more (beta14).
        // The shelves are gentle and leak into the middle band, so the three are corrected until the
        // response at the bands' centres is the target (a few rounds). lowDb, highDb: of one run.
        struct ThreeBand { float gain, lowDb, highDb; };
        ThreeBand DesignThreeBand( const float target[ 3 ], int sampleRate )
        {
            const float rate = float( sampleRate );
            const float a1 = Shelf::Coefficient( 1000.0f, sampleRate ), a5 = Shelf::Coefficient( 5000.0f, sampleRate );
            constexpr float kHz[ 3 ] = { 400.0f, 2500.0f, 10000.0f };
            std::complex<float> lp1[ 3 ], hp5[ 3 ];
            for ( int b = 0; b < 3; b++ )
            {
                const std::complex<float> zi = std::polar( 1.0f, -6.2831853f * std::min( kHz[ b ], 0.45f * rate ) / rate );
                lp1[ b ] = a1 / ( 1.0f - ( 1.0f - a1 ) * zi );
                hp5[ b ] = 1.0f - a5 / ( 1.0f - ( 1.0f - a5 ) * zi );
            }
            const float t[ 3 ] = { std::max( 1e-6f, target[ 0 ] ), std::max( 1e-6f, target[ 1 ] ), std::max( 1e-6f, target[ 2 ] ) };
            float g = t[ 1 ], gl = std::sqrt( t[ 0 ] / t[ 1 ] ), gh = std::sqrt( t[ 2 ] / t[ 1 ] );
            for ( int round = 0; round < 8; round++ )
            {
                float actual[ 3 ];
                for ( int b = 0; b < 3; b++ ) actual[ b ] = g * std::norm( ( 1.0f + ( gl - 1.0f ) * lp1[ b ] ) * ( 1.0f + ( gh - 1.0f ) * hp5[ b ] ) );   // norm: twice
                g *= t[ 1 ] / std::max( 1e-9f, actual[ 1 ] );
                gl = std::clamp( gl * std::sqrt( t[ 0 ] / std::max( 1e-9f, actual[ 0 ] ) ), 0.05f, 16.0f );
                gh = std::clamp( gh * std::sqrt( t[ 2 ] / std::max( 1e-9f, actual[ 2 ] ) ), 0.05f, 16.0f );
            }
            return { g, 20.0f * std::log10( gl ), 20.0f * std::log10( gh ) };
        }
        // A voice giving way fades this fast (round 11: 15 ms ended on a -11 dB step; 40 ms and a
        // fade that reaches 0 don't click).
        constexpr float kStealFadeSeconds = 0.04f;
        constexpr float kAntiClickSeconds = 0.005f;   // a stop with fade 0 still ramps to 0 over this (as vanilla's cut, without the step)
        constexpr float kLeaveRoomSeconds = 0.4f;     // a room you walk out of goes from all round you to its doorway over this
        constexpr float kRetireSeconds = 0.3f;        // a room's tail that gave its bus away fades out over this

        inline float Hermite( float xm1, float x0, float x1, float x2, float t )
        {
            const float c = ( x1 - xm1 ) * 0.5f;
            const float v = x0 - x1;
            const float w = c + v;
            const float a = w + v + ( x2 - x0 ) * 0.5f;
            const float b = w + a;
            return ( ( ( a * t ) - b ) * t + c ) * t + x0;
        }

        // Round 11: an eased direction's turn. Unit vector u turned toward unit vector t by at most
        // `angle` radians, on the great circle (straight opposite: about the vertical), so a turn
        // keeps its length instead of shrinking through the middle as a linear blend would.
        inline Vec3 TurnToward( Vec3 u, Vec3 t, float angle )
        {
            const float full = std::acos( std::clamp( Dot( u, t ), -1.0f, 1.0f ) );
            if ( full <= angle ) return t;
            Vec3 ortho = t - u * Dot( u, t );
            float ol = std::sqrt( Dot( ortho, ortho ) );
            if ( ol < 1e-5f )
            {
                ortho = std::fabs( u.z ) < 0.9f ? Vec3{ -u.y, u.x, 0.0f } : Vec3{ 1.0f, 0.0f, 0.0f };
                ortho = ortho - u * Dot( u, ortho );
                ol = std::sqrt( Dot( ortho, ortho ) );
                if ( ol < 1e-6f ) return t;
            }
            const Vec3 r = u * std::cos( angle ) + ortho * ( std::sin( angle ) / ol );
            const float rl = std::sqrt( Dot( r, r ) );
            return rl > 1e-6f ? r * ( 1.0f / rl ) : t;
        }

        // How far an eased direction turns this block toward a target `full` radians away: tau
        // 120 ms, at most 360 degrees a second (directions.md section 4).
        inline float TurnStep( float full, float dt )
        {
            return std::min( full * ( 1.0f - std::exp( -dt / 0.12f ) ), 6.2831853f * dt );
        }
    }

    Engine::Engine() = default;

    Engine::~Engine()
    {
        Shutdown();
    }

    bool Engine::Init( const EngineConfig& config, std::string& error )
    {
        if ( m_initialised ) return true;
        m_config = config;

        IPLContextSettings contextSettings{};
        contextSettings.version = STEAMAUDIO_VERSION;
        if ( iplContextCreate( &contextSettings, &m_context ) != IPL_STATUS_SUCCESS )
        {
            error = "iplContextCreate failed";
            return false;
        }

        IPLAudioSettings audio{ config.sampleRate, config.frameSize };
        IPLHRTFSettings hrtfSettings{};
        hrtfSettings.type = IPL_HRTFTYPE_DEFAULT;
        hrtfSettings.volume = 1.0f;
        hrtfSettings.normType = IPL_HRTFNORMTYPE_RMS;   // similar loudness from every direction
        if ( iplHRTFCreate( m_context, &audio, &hrtfSettings, &m_hrtf ) != IPL_STATUS_SUCCESS )
        {
            error = "iplHRTFCreate failed";
            Shutdown();
            return false;
        }

        m_voices.clear();
        const int slots = std::min( config.maxVoices + std::max( 0, config.reserveVoices ), 1024 );   // freed-slot queue holds 1024
        for ( int i = 0; i < slots; i++ )
        {
            auto v = std::make_unique<Voice>();
            v->slot = uint32_t( i );
            IPLDirectEffectSettings directSettings{ 1 };
            IPLBinauralEffectSettings binauralSettings{ m_hrtf };
            if ( iplDirectEffectCreate( m_context, &audio, &directSettings, &v->direct ) != IPL_STATUS_SUCCESS ||
                 iplBinauralEffectCreate( m_context, &audio, &binauralSettings, &v->binaural ) != IPL_STATUS_SUCCESS ||
                 AllocateSilent( m_context, 1, config.frameSize, &v->in ) != IPL_STATUS_SUCCESS ||
                 AllocateSilent( m_context, 1, config.frameSize, &v->directOut ) != IPL_STATUS_SUCCESS ||
                 AllocateSilent( m_context, 2, config.frameSize, &v->out ) != IPL_STATUS_SUCCESS ||
                 AllocateSilent( m_context, 1, config.frameSize, &v->pathIn ) != IPL_STATUS_SUCCESS ||
                 AllocateSilent( m_context, 2, config.frameSize, &v->pathOut ) != IPL_STATUS_SUCCESS )
            {
                m_voices.push_back( std::move( v ) );
                error = "could not create voice effects";
                Shutdown();
                return false;
            }
            IPLPathEffectSettings pathSettings{};
            pathSettings.maxOrder = 1;
            pathSettings.spatialize = IPL_TRUE;
            pathSettings.speakerLayout.type = IPL_SPEAKERLAYOUTTYPE_STEREO;
            pathSettings.hrtf = m_hrtf;
            v->early.Init( config.sampleRate, config.frameSize );
            if ( iplPathEffectCreate( m_context, &audio, &pathSettings, &v->path ) != IPL_STATUS_SUCCESS ) v->path = nullptr;   // pathing just stays off for it
            m_voices.push_back( std::move( v ) );
        }

        if ( !m_earlyBus.Init( m_context, m_hrtf, config.sampleRate, config.frameSize ) )
        {
            error = "could not create the wall reflections";
            Shutdown();
            return false;
        }
        // kRoomBuses for the rooms, then kRetireBuses for tails that had to give theirs away.
        m_roomBuses = std::make_unique<RoomBus[]>( size_t( kRoomBuses + kRetireBuses ) );
        for ( int k = 0; k < kRoomBuses + kRetireBuses; k++ )
        {
            RoomBus& b = m_roomBuses[ size_t( k ) ];
            b.reverb.Init( config.sampleRate );
            b.reverb.CountFromTheSound( true );
            b.send.assign( size_t( config.frameSize ), 0.0f );
            b.wetL.assign( size_t( config.frameSize ), 0.0f );
            b.wetR.assign( size_t( config.frameSize ), 0.0f );
            IPLBinauralEffectSettings binauralSettings{ m_hrtf };
            if ( iplBinauralEffectCreate( m_context, &audio, &binauralSettings, &b.binaural ) != IPL_STATUS_SUCCESS ||
                 AllocateSilent( m_context, 1, config.frameSize, &b.mono ) != IPL_STATUS_SUCCESS ||
                 AllocateSilent( m_context, 2, config.frameSize, &b.out ) != IPL_STATUS_SUCCESS )
            {
                error = "could not create the room reverbs";
                Shutdown();
                return false;
            }
        }

        m_slots.assign( size_t( slots ), SlotInfo{} );
        m_directions = std::make_unique<DirectionProbe[]>( size_t( slots ) );
        m_poisoned = std::make_unique<std::atomic<bool>[]>( size_t( slots ) );
        for ( int i = 0; i < slots; i++ ) m_poisoned[ size_t( i ) ] = false;
        m_heardNow = std::make_unique<HeardNow[]>( size_t( slots ) );
        m_audioSettings = audio;
        m_repairedVoices = 0;
        m_heard = 0;
        m_occlusion = std::make_unique<Occlusion>( slots + kOthers );
        for ( Other& o : m_others ) o = {};
        m_occlusion->Start();
        m_send.assign( size_t( config.frameSize ), 0.0f );
        m_farSend.assign( size_t( config.frameSize ), 0.0f );
        m_sendTone.assign( size_t( config.frameSize ), 0.0f );
        for ( auto& b : m_spotSend ) b.assign( size_t( config.frameSize ), 0.0f );
        {
            // Reverb is optional: without it PBS still plays (direct sound only).
            std::string reverbError;
            m_reflections = std::make_unique<Reflections>();
            if ( !m_reflections->Init( m_context, m_hrtf, config.sampleRate, config.frameSize, reverbError, true, slots ) ) m_reflections.reset();
            else m_reflections->SetDistanceSettings( m_settings.distance );
        }
        m_commands = std::make_unique<SpscQueue<Command, kCommandCapacity>>();
        m_deferred = std::make_unique<std::deque<Command>>();
        m_freedSlots = std::make_unique<SpscQueue<uint32_t, 1024>>();
        m_mixL.assign( config.frameSize, 0.0f );
        m_mixR.assign( config.frameSize, 0.0f );
        m_pending.assign( size_t( config.frameSize ) * 2, 0.0f );
        m_pendingFrames = 0;
        m_limiter.Configure( config.sampleRate, config.limiterCeilingDb );
        m_listener = ListenerState{};
        m_settings = EngineSettings{};
        m_paused = false;
        m_pauseGain = 1.0f;
        m_masterApplied = -1.0f;

        m_sounds.Start( config.sampleRate );
        m_initialised = true;

        if ( config.openDevice && !RestartDevice( error ) )
        {
            Shutdown();
            return false;
        }
        return true;
    }

    bool Engine::RestartDevice( std::string& error )
    {
        if ( m_device && m_device->initialised )
        {
            ma_device_uninit( &m_device->device );
            m_device->initialised = false;
        }
        m_device = std::make_unique<Device>();

        ma_device_config cfg = ma_device_config_init( ma_device_type_playback );
        cfg.playback.format = ma_format_f32;
        cfg.playback.channels = 2;
        cfg.sampleRate = ma_uint32( m_config.sampleRate );
        cfg.periodSizeInFrames = ma_uint32( m_config.frameSize );
        cfg.periods = 2;   // 2 x 5.3 ms requested; WASAPI may round up to its engine period
        cfg.performanceProfile = ma_performance_profile_low_latency;
        cfg.dataCallback = DataCallback;
        cfg.notificationCallback = NotificationCallback;
        cfg.pUserData = this;

        if ( ma_device_init( nullptr, &cfg, &m_device->device ) != MA_SUCCESS )
        {
            error = "could not open the audio output device";
            return false;
        }
        m_device->initialised = true;
        if ( ma_device_start( &m_device->device ) != MA_SUCCESS )
        {
            error = "could not start the audio output device";
            return false;
        }
        return true;
    }

    void Engine::Shutdown()
    {
        // Stop the audio thread first: nothing below may run while Render() can.
        if ( m_device && m_device->initialised ) ma_device_uninit( &m_device->device );
        m_device.reset();
        if ( m_occlusion ) m_occlusion->Stop();
        m_occlusion.reset();
        if ( m_reflections ) m_reflections->Shutdown();
        m_reflections.reset();

        m_sounds.Stop();

        for ( auto& v : m_voices )
        {
            if ( v->in.data ) iplAudioBufferFree( m_context, &v->in );
            if ( v->directOut.data ) iplAudioBufferFree( m_context, &v->directOut );
            if ( v->out.data ) iplAudioBufferFree( m_context, &v->out );
            if ( v->direct ) iplDirectEffectRelease( &v->direct );
            if ( v->pathIn.data ) iplAudioBufferFree( m_context, &v->pathIn );
            if ( v->pathOut.data ) iplAudioBufferFree( m_context, &v->pathOut );
            if ( v->path ) iplPathEffectRelease( &v->path );
            if ( v->binaural ) iplBinauralEffectRelease( &v->binaural );
        }
        m_voices.clear();
        if ( m_roomBuses )
        {
            for ( int k = 0; k < kRoomBuses + kRetireBuses; k++ )
            {
                RoomBus& b = m_roomBuses[ size_t( k ) ];
                if ( b.binaural ) iplBinauralEffectRelease( &b.binaural );
                if ( b.mono.data ) iplAudioBufferFree( m_context, &b.mono );
                if ( b.out.data ) iplAudioBufferFree( m_context, &b.out );
            }
        }
        m_roomBuses.reset();
        if ( m_context ) m_earlyBus.Shutdown();
        m_regions = nullptr;
        m_regionCount = 0;
        m_regionTables.clear();
        m_propagator.reset();
        m_soundMap.reset();

        if ( m_hrtf ) iplHRTFRelease( &m_hrtf );
        if ( m_context ) iplContextRelease( &m_context );
        m_hrtf = nullptr;
        m_context = nullptr;

        m_commands.reset();
        m_deferred.reset();
        m_freedSlots.reset();
        m_poisoned.reset();
        m_heardNow.reset();
        m_activeVoices = 0;
        m_initialised = false;
    }

    // Sends a command to the audio thread. While the audio thread takes none (the output device is
    // gone, round 14), latest-state commands give way first, keeping the last kCommandReserve places
    // for the rest; a command that must arrive and still finds no place waits on the game thread
    // and goes first, in order, with the next command sent (SetListener sends one every frame).
    // True when the command is sent or waiting to be.
    bool Engine::PushCommand( const Command& c )
    {
        if ( !m_commands )
        {
            m_dropped++;
            return false;
        }
        FlushDeferred();
        if ( m_deferred->empty() &&
             !( Superseded( c.type ) && m_commands->SizeApprox() > kCommandCapacity - kCommandReserve ) && m_commands->Push( c ) )
            return true;
        if ( MustArrive( c.type ) )
        {
            // Settings and Pause carry the whole state: a newer one replaces one still waiting.
            if ( c.type == CommandType::Settings || c.type == CommandType::Pause )
                for ( Command& w : *m_deferred )
                    if ( w.type == c.type ) { w = c; return true; }
            if ( m_deferred->size() < kMaxDeferred )
            {
                m_deferred->push_back( c );
                return true;
            }
        }
        m_dropped++;
        return false;
    }

    void Engine::FlushDeferred()
    {
        while ( m_deferred && !m_deferred->empty() && m_commands->Push( m_deferred->front() ) ) m_deferred->pop_front();
    }

    void Engine::DrainFreedSlots()
    {
        uint32_t slot;
        while ( m_freedSlots && m_freedSlots->Pop( slot ) )
        {
            if ( slot >= m_slots.size() || !m_slots[ slot ].busy ) continue;
            if ( !m_slots[ slot ].stopping ) m_heard--;
            m_slots[ slot ].busy = false;
            m_slots[ slot ].stopping = false;
            if ( m_occlusion ) m_occlusion->ClearSource( slot );
            if ( m_reflections ) m_reflections->ClearPathSource( slot );
        }
    }

    // How loud a sound is for the listener (linear), for choosing which one gives way when every
    // voice is taken; `reaches`: the share of it that gets past the walls. Loops count double:
    // cutting one is a sound that never comes back, while a one-shot would end soon anyway.
    float Engine::Loudness( float volume, int level, bool loops, Vec3 position, float reaches ) const
    {
        const Vec3 d = position - m_gameListener.position;
        const float gain = volume * DistanceGain( UnitsToMetres( std::sqrt( Dot( d, d ) ) ), level, m_gameDistance ) * reaches;
        return loops ? gain * 2.0f : gain;
    }

    // The same for a playing one: as the audio thread last heard it, else (not heard yet: on its
    // way at the speed of sound) by its distance.
    float Engine::HeardLoudness( size_t slot ) const
    {
        const SlotInfo& s = m_slots[ slot ];
        if ( m_heardNow && m_heardNow[ slot ].generation.load( std::memory_order_acquire ) == s.generation )
            return s.volume * m_heardNow[ slot ].gain.load( std::memory_order_relaxed ) * ( s.loops ? 2.0f : 1.0f );
        return Loudness( s.volume, s.level, s.loops, s.position );
    }

    void Engine::MarkStopping( uint32_t slot )
    {
        if ( slot >= m_slots.size() || !m_slots[ slot ].busy || m_slots[ slot ].stopping ) return;
        m_slots[ slot ].stopping = true;
        m_heard--;
    }

    VoiceHandle Engine::Play( const PlayParams& requested, PlayResult* result )
    {
        PlayParams params = requested;
        if ( params.attached ) params.position = m_gameListener.position + params.attachOffset;
        PlayResult dummy;
        PlayResult& r = result ? *result : dummy;
        r = PlayResult::NotReady;
        if ( !m_initialised || !Finite( params ) ) return kNoVoice;
        DrainFreedSlots();

        const SoundData* data = m_sounds.Get( params.sound );
        if ( !data )
        {
            r = PlayResult::NotLoaded;
            return kNoVoice;
        }

        // No output device runs (headphones pulled out, the driver restarting): a sound that is over by
        // the time it is back would only burst out then with all the others. Loops wait for it.
        const bool endless = params.loop || ( data->Loops() && !params.once );
        if ( m_config.openDevice && !endless && !( m_device && m_device->initialised && ma_device_is_started( &m_device->device ) ) ) return kNoVoice;

        int slotIndex = -1;
        for ( size_t i = 0; i < m_slots.size(); i++ )
            if ( !m_slots[ i ].busy ) { slotIndex = int( i ); break; }

        SlotInfo info;
        info.busy = true;
        info.volume = params.volume;
        info.level = params.level;
        info.loops = endless;
        info.position = params.position;
        info.attached = params.attached;
        info.attachOffset = params.attachOffset;

        // Every voice is taken: the quietest one gives way if the new sound is louder (plan A16,
        // as Source steals channels). Equally quiet: the oldest goes.
        int victim = -1;
        if ( m_heard >= uint32_t( m_config.maxVoices ) )
        {
            float lowest = 0.0f;
            for ( size_t i = 0; i < m_slots.size(); i++ )
            {
                const SlotInfo& s = m_slots[ i ];
                if ( !s.busy || s.stopping ) continue;
                const float p = HeardLoudness( i );
                if ( victim < 0 || p < lowest || ( p == lowest && s.order < m_slots[ size_t( victim ) ].order ) )
                {
                    victim = int( i );
                    lowest = p;
                }
            }
            // The new one behind something: half of it, about what a way round or the rooms' reverb
            // leaves (its real one is only worked out once it plays). A gun that points away counts as
            // one that doesn't: its echo is as loud.
            float reaches = 1.0f;
            if ( m_occlusion && params.level > 0 && m_occlusion->HasWorld() )
            {
                const DirectPath path = m_occlusion->Estimate( m_gameListener.position, params.position, params.group, params.level );
                reaches = path.occlusion + ( 1.0f - path.occlusion ) * std::max( 0.5f, std::min( 1.0f, path.transmission[ 1 ] ) );
            }
            const float mine = Loudness( info.volume * std::max( 1.0f, params.roomSend ), info.level, info.loops, info.position, reaches );
            if ( victim < 0 || lowest >= mine )
            {
                m_rejected++;
                r = PlayResult::Busy;
                return kNoVoice;
            }
        }
        if ( slotIndex < 0 )
        {
            // Every slot is busy, including those still fading out.
            m_rejected++;
            r = PlayResult::Busy;
            return kNoVoice;
        }

        const uint32_t slot = uint32_t( slotIndex );
        if ( m_poisoned[ slot ].load( std::memory_order_acquire ) )
        {
            // Its last sound put out a non-finite sample: the direct effect keeps that state through
            // a reset, so it gets a new one. The voice is free: the audio thread released it and
            // touches it again only after the Play below.
            Voice& v = *m_voices[ slot ];
            IPLDirectEffectSettings directSettings{ 1 };
            IPLDirectEffect fresh = nullptr;
            if ( iplDirectEffectCreate( m_context, &m_audioSettings, &directSettings, &fresh ) == IPL_STATUS_SUCCESS )
            {
                iplDirectEffectRelease( &v.direct );
                v.direct = fresh;
                m_repairedVoices++;
                m_poisoned[ slot ].store( false, std::memory_order_relaxed );
            }
        }
        uint16_t gen = uint16_t( m_slots[ slot ].generation + 1 );
        if ( gen == 0 ) gen = 1;

        Command c;
        c.type = CommandType::Play;
        c.slot = slot;
        c.generation = gen;
        c.play = params;
        c.data = data;
        c.inWater = params.inWater || ( m_occlusion && params.level > 0 && m_occlusion->InWater( params.position ) );
        const bool traced = m_occlusion && params.level > 0 && m_occlusion->HasWorld();
        if ( traced )
        {
            // One line now, so a sound behind a wall doesn't start at full loudness.
            c.path = m_occlusion->Estimate( m_gameListener.position, params.position, params.group, params.level );
            c.hasPath = true;
        }
        if ( m_propagator && params.level > 0 )
        {
            // And its way through the rooms, so a shot next door starts from the doorway, with the
            // room's reverb from its first moment (the occlusion thread takes over a little later).
            // In your own room that is quick (no way to search); in another, the way search took
            // 2 ms of the game's frame per sound on gm_construct and 140 ms on a big map (round 14),
            // so there the occlusion thread works it out (it runs at once for a new sound) and the
            // voice waits for it, at most 60 ms, as for its first occlusion result.
            const soundmap::SoundMap& map = m_propagator->Map();
            const int listenerRegion = map.RegionAt( m_gameListener.position ), sourceRegion = map.RegionAt( params.position );
            if ( traced && listenerRegion >= 0 && sourceRegion >= 0 && listenerRegion != sourceRegion ) c.awaitProp = true;
            else
            {
                c.prop = m_propagator->Compute( m_gameListener.position, params.position, listenerRegion, sourceRegion );
                c.hasProp = true;
            }
        }
        if ( !PushCommand( c ) )
        {
            r = PlayResult::QueueFull;
            return kNoVoice;
        }
        if ( m_occlusion ) m_occlusion->SetSource( slot, gen, params.position, params.group, params.level );
        if ( m_reflections && params.level > 0 ) m_reflections->SetPathSource( slot, gen, params.position, params.level );

        if ( victim >= 0 )
        {
            // Stealing is immediate: no speed-of-sound hold (the slot is needed now).
            Command s;
            s.type = CommandType::Stop;
            s.slot = uint32_t( victim );
            s.generation = m_slots[ size_t( victim ) ].generation;
            s.fadeSeconds = kStealFadeSeconds;
            s.stopNow = true;
            if ( PushCommand( s ) ) MarkStopping( uint32_t( victim ) );
            m_stolen++;
        }

        info.generation = gen;
        info.order = ++m_playOrder;
        m_slots[ slot ] = info;
        m_heard++;
        m_activeVoices++;
        r = PlayResult::Ok;
        return ( VoiceHandle( gen ) << 16 ) | ( slot + 1 );
    }

    void Engine::Update( VoiceHandle voice, Vec3 position, Vec3 velocity, float volume, float pitch, bool inWater )
    {
        if ( !m_initialised || voice == kNoVoice ) return;
        Command c;
        c.type = CommandType::Update;
        c.slot = ( voice & 0xFFFF ) - 1;
        c.generation = uint16_t( voice >> 16 );
        // Not finite (round 14): the sound keeps its place and motion, its volume or its pitch.
        c.keepMotion = !Finite( position ) || !Finite( velocity );
        c.keepVolume = !Finite( volume );
        c.keepPitch = !Finite( pitch );
        if ( c.keepMotion ) position = velocity = Vec3{};
        if ( c.slot < m_slots.size() && m_slots[ c.slot ].busy && m_slots[ c.slot ].generation == c.generation )
        {
            if ( m_slots[ c.slot ].attached ) position = m_gameListener.position + m_slots[ c.slot ].attachOffset;
            if ( !c.keepVolume ) m_slots[ c.slot ].volume = volume;
            if ( !c.keepMotion )
            {
                m_slots[ c.slot ].position = position;
                if ( m_occlusion ) m_occlusion->SetSource( c.slot, c.generation, position );
                if ( m_reflections && m_slots[ c.slot ].level > 0 ) m_reflections->SetPathSource( c.slot, c.generation, position, m_slots[ c.slot ].level );
            }
        }
        c.position = position;
        c.velocity = velocity;
        c.volume = c.keepVolume ? 1.0f : volume;
        c.pitch = c.keepPitch ? 1.0f : pitch;
        c.inWater = inWater || ( m_occlusion && !c.keepMotion && m_occlusion->InWater( position ) );
        PushCommand( c );
    }

    void Engine::Stop( VoiceHandle voice, float fadeSeconds )
    {
        if ( !m_initialised || voice == kNoVoice ) return;
        Command c;
        c.type = CommandType::Stop;
        c.slot = ( voice & 0xFFFF ) - 1;
        c.generation = uint16_t( voice >> 16 );
        c.fadeSeconds = fadeSeconds;
        if ( PushCommand( c ) && c.slot < m_slots.size() && m_slots[ c.slot ].generation == c.generation ) MarkStopping( c.slot );
    }

    void Engine::StopAll()
    {
        if ( !m_initialised ) return;
        Command c;
        c.type = CommandType::StopAll;
        if ( PushCommand( c ) )
            for ( size_t i = 0; i < m_slots.size(); i++ ) MarkStopping( uint32_t( i ) );
    }

    float Engine::HearOther( int key, Vec3 at, int group )
    {
        if ( !m_initialised || !m_occlusion || !m_occlusion->HasWorld() || !std::isfinite( at.x + at.y + at.z ) ) return 1.0f;
        int slot = -1;
        for ( int i = 0; i < kOthers && slot < 0; i++ ) if ( m_others[ i ].used && m_others[ i ].key == key ) slot = i;
        for ( int i = 0; i < kOthers && slot < 0; i++ )
            if ( !m_others[ i ].used )
            {
                slot = i;
                m_others[ i ].used = true;
                m_others[ i ].key = key;
                if ( ++m_others[ i ].generation == 0 ) m_others[ i ].generation = 1;
            }
        DirectPath path;
        soundmap::Propagation travel;
        if ( slot >= 0 )
        {
            Other& o = m_others[ slot ];
            o.asked = std::chrono::steady_clock::now();
            const uint32_t place = uint32_t( m_slots.size() ) + uint32_t( slot );
            m_occlusion->SetSource( place, o.generation, at, group );
            if ( !m_occlusion->Result( place, o.generation, path ) ) path = m_occlusion->Estimate( m_gameListener.position, at, group );
            else m_occlusion->PropagationFor( place, o.generation, travel );
        }
        else path = m_occlusion->Estimate( m_gameListener.position, at, group );   // more of them than there are places
        const Vec3 to = at - m_gameListener.position;
        const float away = std::max( 1.0f, std::sqrt( to.x * to.x + to.y * to.y + to.z * to.z ) );
        const float straight = path.occlusion + ( 1.0f - path.occlusion ) * path.transmission[ 1 ];
        float energy = straight * straight;
        if ( path.bent && path.bendLength > 1.0f )
        {
            const float round = path.bend[ 1 ] * std::min( 1.0f, away / path.bendLength );
            energy += round * round;
        }
        for ( int w = 0; w < travel.wayCount; w++ )
        {
            const float nearer = away / std::max( away, travel.ways[ w ].spread );
            energy += std::pow( 10.0f, -travel.ways[ w ].loss[ 1 ] / 10.0f ) * nearer * nearer;
        }
        return std::min( 1.0f, std::sqrt( energy ) );
    }

    void Engine::SetListener( const ListenerState& listener )
    {
        if ( !m_initialised ) return;
        if ( !Finite( listener ) )
        {
            // Not finite (round 14): the listener stays where it was; what waits to be sent still goes.
            FlushDeferred();
            return;
        }
        Command c;
        c.type = CommandType::Listener;
        c.listener = listener;
        c.inWater = m_submerged || ( m_occlusion && m_occlusion->InWater( listener.position ) );
        m_listenerInWaterShared = c.inWater;
        m_gameListener = listener;
        // Attached voices go where the listener goes, for the occlusion and pathing threads too.
        for ( uint32_t i = 0; i < m_slots.size(); i++ )
        {
            SlotInfo& s = m_slots[ i ];
            if ( !s.busy || !s.attached ) continue;
            s.position = listener.position + s.attachOffset;
            if ( m_occlusion ) m_occlusion->SetSource( i, s.generation, s.position );
            if ( m_reflections && s.level > 0 ) m_reflections->SetPathSource( i, s.generation, s.position, s.level );
        }
        if ( m_occlusion ) m_occlusion->SetListener( listener.position );
        for ( int i = 0; i < kOthers; i++ )
            if ( m_others[ i ].used && std::chrono::steady_clock::now() - m_others[ i ].asked > std::chrono::seconds( 1 ) )
            {
                m_others[ i ].used = false;
                if ( m_occlusion ) m_occlusion->ClearSource( uint32_t( m_slots.size() ) + uint32_t( i ) );
            }
        if ( m_reflections )
        {
            m_reflections->SetListener( listener );
            m_reflections->Update();   // once a frame, on the game thread
        }
        PushCommand( c );
    }

    void Engine::SetSettings( const EngineSettings& requested )
    {
        if ( !m_initialised ) return;
        // Round 14: a setting that isn't finite (a cvar set to "nan" reads as NaN) keeps its last
        // value; it reached every voice's gain and the reverbs, and the output stayed silenced.
        static_assert( sizeof( EngineSettings ) == 100 && sizeof( DistanceSettings ) == 32, "a new setting: keep it finite here too" );
        EngineSettings settings = requested;
        const EngineSettings& last = m_gameSettings;
        auto keep = []( float& f, float previous ) { if ( !std::isfinite( f ) ) f = previous; };
        keep( settings.distance.referenceMetres, last.distance.referenceMetres );
        keep( settings.distance.levelCompression, last.distance.levelCompression );
        keep( settings.distance.rolloff, last.distance.rolloff );
        keep( settings.distance.distanceScale, last.distance.distanceScale );
        keep( settings.distance.maxRangeScale, last.distance.maxRangeScale );
        keep( settings.distance.fadeStart, last.distance.fadeStart );
        keep( settings.distance.fadeEnd, last.distance.fadeEnd );
        keep( settings.distance.full, last.distance.full );
        keep( settings.masterGain, last.masterGain );
        keep( settings.calibrationGain, last.calibrationGain );
        keep( settings.dopplerAmount, last.dopplerAmount );
        keep( settings.widthBoost, last.widthBoost );
        keep( settings.heightBoost, last.heightBoost );
        keep( settings.cabinMuffle, last.cabinMuffle );
        keep( settings.ringToneLevel, last.ringToneLevel );
        keep( settings.wind, last.wind );
        keep( settings.bodyBlock, last.bodyBlock );
        keep( settings.otherRooms, last.otherRooms );
        keep( settings.earlyLevel, last.earlyLevel );
        keep( settings.wallSound, last.wallSound );
        keep( settings.farRoom, last.farRoom );
        keep( settings.tone.lowCutHz, last.tone.lowCutHz );
        keep( settings.tone.highCutHz, last.tone.highCutHz );
        keep( settings.tone.driveDb, last.tone.driveDb );
        m_gameSettings = settings;
        Command c;
        c.type = CommandType::Settings;
        c.settings = settings;
        m_gameDistance = settings.distance;
        if ( m_reflections ) m_reflections->SetDistanceSettings( settings.distance );
        PushCommand( c );
    }

    bool Engine::VoiceEnergy( VoiceHandle voice, double out[ 4 ], float& occlusion, bool& pathing ) const
    {
        const uint32_t slot = ( voice & 0xFFFF ) - 1;
        if ( !m_directions || voice == kNoVoice || slot >= m_slots.size() ) return false;
        const DirectionProbe& d = m_directions[ slot ];
        if ( d.generation.load( std::memory_order_acquire ) != uint16_t( voice >> 16 ) ) return false;
        out[ 0 ] = d.energyLeft.load();
        out[ 1 ] = d.energyRight.load();
        out[ 2 ] = d.pathLeft.load();
        out[ 3 ] = d.pathRight.load();
        occlusion = d.occlusion.load();
        pathing = d.pathing.load();
        return true;
    }

    bool Engine::VoiceAlive( VoiceHandle voice )
    {
        DrainFreedSlots();
        const uint32_t slot = ( voice & 0xFFFF ) - 1;
        if ( voice == kNoVoice || slot >= m_slots.size() ) return false;
        const SlotInfo& s = m_slots[ slot ];
        return s.busy && !s.stopping && s.generation == uint16_t( voice >> 16 );
    }

    void Engine::Meter( double out[ 5 ] ) const
    {
        for ( int k = 0; k < 5; k++ ) out[ k ] = m_meter[ k ].load( std::memory_order_relaxed );
    }

    bool Engine::VoiceDirection( VoiceHandle voice, Vec3& direction, Vec3& listener ) const
    {
        const uint32_t slot = ( voice & 0xFFFF ) - 1;
        if ( !m_directions || voice == kNoVoice || slot >= m_slots.size() ) return false;
        const DirectionProbe& d = m_directions[ slot ];
        if ( d.generation.load( std::memory_order_acquire ) != uint16_t( voice >> 16 ) ) return false;
        direction = { d.x.load(), d.y.load(), d.z.load() };
        listener = { d.lx.load(), d.ly.load(), d.lz.load() };
        return true;
    }

    void Engine::EarRing( float intensity, float tone )
    {
        // The older call: intensity 0..1 to 2 to 4 s of silence and 5 to 15 s back.
        const float i = std::clamp( intensity, 0.0f, 1.0f );
        DeafParams p;
        p.silence = 2.0f + 2.0f * i;
        p.recovery = 5.0f + 10.0f * i;
        p.tone = std::clamp( tone, 0.0f, 1.0f );
        p.depth = std::min( 1.0f, 0.5f + i );
        Deafen( p );
    }

    void Engine::EndDeafness( float fadeSeconds )
    {
        if ( !m_initialised || !Finite( fadeSeconds ) ) return;   // round 14: std::clamp keeps a NaN
        Command c;
        c.type = CommandType::Ring;
        c.deafEnd = true;
        c.deaf.recovery = std::clamp( fadeSeconds, 0.02f, 5.0f );
        PushCommand( c );
    }

    void Engine::Deafen( const DeafParams& params )
    {
        // Round 14: a NaN here (std::clamp keeps one) would leave the hearing curve NaN for good.
        if ( !m_initialised || !Finite( params.silence ) || !Finite( params.recovery ) || !Finite( params.tone ) || !Finite( params.depth ) ) return;
        Command c;
        c.type = CommandType::Ring;
        c.deaf = params;
        c.deaf.silence = std::clamp( params.silence, 0.0f, 30.0f );
        c.deaf.recovery = std::clamp( params.recovery, 0.05f, 60.0f );
        c.deaf.tone = std::clamp( params.tone, 0.0f, 1.0f );
        c.deaf.depth = std::clamp( params.depth, 0.0f, 1.0f );
        PushCommand( c );
    }

    void Engine::SetBodies( const std::vector<Body>& bodies )
    {
        if ( !m_initialised ) return;
        Command c;
        c.type = CommandType::Bodies;
        c.bodyCount = 0;
        for ( size_t i = 0; i < bodies.size() && c.bodyCount < 24; i++ )
            if ( Finite( bodies[ i ] ) ) c.bodies[ c.bodyCount++ ] = bodies[ i ];   // round 14: non-finite ones left out
        PushCommand( c );
    }

    void Engine::SetPaused( bool paused )
    {
        if ( !m_initialised ) return;
        Command c;
        c.type = CommandType::Pause;
        c.paused = paused;
        PushCommand( c );
    }

    void Engine::SetSoundMap( std::shared_ptr<const soundmap::SoundMap> map, std::shared_ptr<const soundmap::Propagator> built )
    {
        if ( !m_initialised || map == m_soundMap ) return;
        m_propagator.reset();   // it reads the old map
        m_soundMap = std::move( map );
        if ( built && ( !m_soundMap || &built->Map() != m_soundMap.get() ) ) built.reset();
        Command c;
        c.type = CommandType::SoundMap;
        if ( m_soundMap )
        {
            m_propagator = built ? std::make_unique<soundmap::Propagator>( *built ) : std::make_unique<soundmap::Propagator>( *m_soundMap );
            auto table = std::make_unique<std::vector<RegionAcoustic>>( m_soundMap->regions.size() );
            std::unordered_map<int, int> spaceBus;
            for ( size_t r = 0; r < table->size(); r++ )
            {
                const soundmap::Region& region = m_soundMap->regions[ r ];
                RegionAcoustic& a = ( *table )[ r ];
                a.bus = region.space >= 0 ? spaceBus.emplace( region.space, int( r ) ).first->second : int( r );
                for ( int b = 0; b < 3; b++ )
                {
                    a.reverbTime[ b ] = region.reverbTime[ b ];
                    a.reverberant[ b ] = 16.0f * 3.14159265f / std::max( 0.01f, m_propagator->Absorption( int( r ), b ) );
                }
                a.meanFreePath = region.meanFreePath;
                a.ring = soundmap::OutdoorRing( region );
            }
            c.regions = table->data();
            c.regionCount = int( table->size() );
            m_regionTables.push_back( std::move( table ) );
        }
        if ( m_occlusion ) m_occlusion->SetSoundMap( m_soundMap, std::move( built ) );
        if ( m_reflections ) m_reflections->SetSoundMapMode( m_soundMap != nullptr );
        PushCommand( c );
    }

    float Engine::RoomRingDbForTest( int region ) const
    {
        for ( int k = 0; m_roomBuses && m_regions && region >= 0 && region < m_regionCount && k < kRoomBuses; k++ )
            if ( m_roomBuses[ size_t( k ) ].region == m_regions[ region ].bus ) return 10.0f * std::log10( std::max( 1e-20f, m_roomBuses[ size_t( k ) ].reverb.Energy() ) );
        return -200.0f;
    }

    void Engine::SpoilVoiceForTest( VoiceHandle voice )
    {
        if ( !m_initialised || voice == kNoVoice ) return;
        Command c;
        c.type = CommandType::Spoil;
        c.slot = ( voice & 0xFFFF ) - 1;
        c.generation = uint16_t( voice >> 16 );
        PushCommand( c );
    }

    void Engine::SetDoorOpen( int door, float open )
    {
        if ( !Finite( open ) ) return;
        if ( m_propagator ) m_propagator->SetDoorOpen( door, open );
        if ( m_occlusion ) m_occlusion->SetDoorOpen( door, open );
    }

    EngineStats Engine::Stats()
    {
        DrainFreedSlots();
        EngineStats s;
        s.activeVoices = m_activeVoices.load();
        s.rejectedVoices = m_rejected.load();
        s.stolenVoices = m_stolen.load();
        s.droppedCommands = m_dropped.load();
        s.deferredCommands = m_deferred ? uint32_t( m_deferred->size() ) : 0;
        s.nonFiniteBlocks = m_nonFiniteBlocks.load();
        s.repairedVoices = m_repairedVoices;
        s.blocks = m_blocks.load();
        s.lateBlocks = m_lateBlocks.load();
        s.lastBlockMs = m_lastBlockMs.load();
        s.maxBlockMs = m_maxBlockMs.exchange( 0.0 );
        s.limiterReductionDb = m_limiterDb.exchange( 0.0f );
        s.deviceReroutes = m_reroutes.load();
        s.deviceStops = m_deviceStops.load();
        s.ring = m_ringShared.load();
        s.hearing = m_hearingShared.load();
        s.listenerInWater = m_listenerInWaterShared.load();
        s.deviceRunning = m_device && m_device->initialised && ma_device_is_started( &m_device->device );
        s.soundMemoryBytes = m_sounds.MemoryBytes();
        s.soundMap = m_soundMap != nullptr;
        s.listenerRegion = m_listenerRegionShared.load( std::memory_order_relaxed );
        s.roomReverbs = m_roomBusesShared.load( std::memory_order_relaxed );
        s.reverbsTaken = m_reverbsTaken.load( std::memory_order_relaxed );
        if ( m_device && m_device->initialised )
        {
            const auto& pb = m_device->device.playback;
            const double rate = pb.internalSampleRate ? double( pb.internalSampleRate ) : double( m_config.sampleRate );
            s.deviceSampleRate = int( pb.internalSampleRate );
            s.deviceLatencyMs = 1000.0 * double( pb.internalPeriodSizeInFrames ) * double( pb.internalPeriods ) / rate
                              + 1000.0 * double( m_config.frameSize ) / double( m_config.sampleRate );
        }
        return s;
    }

    void Engine::OnDeviceNotification( int type )
    {
        if ( type == ma_device_notification_type_rerouted ) m_reroutes++;
        if ( type == ma_device_notification_type_stopped ) m_deviceStops++;
    }

    //
    // Audio thread.
    //

    void Engine::ProcessCommands()
    {
        Command c;
        while ( m_commands->Pop( c ) )
        {
            switch ( c.type )
            {
            case CommandType::Play:
            {
                Voice& v = *m_voices[ c.slot ];
                v.active = true;
                v.generation = c.generation;
                v.data = c.data;
                v.params = c.play;
                v.position = c.play.position;
                v.velocity = c.play.velocity;
                v.volume = c.play.volume;
                v.pitch = c.play.pitch;
                v.cursor = 0.0;
                v.sourceEnded = false;
                v.joinLeft = 0;
                if ( v.params.startSeconds > 0.0f && v.data )
                {
                    const SoundData& d = *v.data;
                    v.cursor = double( v.params.startSeconds ) * m_config.sampleRate;
                    v.joinLeft = JoinSamples( m_config.sampleRate );
                    const bool fileLoops = d.Loops() && !v.params.once;
                    const double start = fileLoops ? double( d.loopStart ) : 0.0, end = fileLoops ? double( d.loopEnd ) : double( d.frames );
                    if ( v.cursor >= end )
                    {
                        if ( fileLoops || v.params.loop ) v.cursor = start + std::fmod( v.cursor - start, std::max( 1.0, end - start ) );
                        else v.sourceEnded = true;
                    }
                }
                v.tailBlocks = kTailBlocks;
                v.fadeGain = 1.0f;
                v.fadeStep = 0.0f;
                v.fadeFlush = 0;
                v.stopPending = false;
                v.stopHold = 0;
                v.stopFade = 0.0f;
                v.appliedGain = -1.0f;
                v.pathTarget = c.path;
                v.pathApplied = c.path;
                v.usePath = c.hasPath;
                v.primeDirect = true;
                v.appliedSend = -1.0f;
                v.reverbSpot = -2;
                v.toneLow.Reset();
                v.toneHigh.Reset();
                v.toneDirect.Reset();
                v.tilt[ 0 ].Reset();
                v.tilt[ 1 ].Reset();
                v.appliedEar[ 0 ] = v.appliedEar[ 1 ] = -1.0f;
                v.medium.Reset();
                v.ground.Reset();
                v.bodyShelf.Reset();
                v.bodyDb = 0.0f;
                v.appliedFar = -1.0f;
                v.bendDir = Vec3{};
                v.bendWeight = 0.0f;
                v.inWater = c.inWater;
                v.appliedPathGain = 0.0f;
                if ( v.path ) iplPathEffectReset( v.path );
                v.prop = c.prop;
                v.hasProp = c.hasProp;
                v.awaitPath = m_occlusion && c.hasPath && c.path.occlusion < 0.5f;
                v.awaitProp = v.elsewhere = m_occlusion && c.awaitProp;
                v.awaitBlocks = 0;
                v.wayAmp[ 0 ] = v.wayAmp[ 1 ] = v.wayAmp[ 2 ] = 0.0f;
                for ( auto& kind : v.wallAmp ) for ( float& a : kind ) a = 0.0f;
                v.wallSend[ 0 ] = v.wallSend[ 1 ] = v.wallSend[ 2 ] = 0.0f;
                for ( Shelf& f : v.wayLow ) f.Reset();
                for ( Shelf& f : v.wayHigh ) f.Reset();
                v.mediumLogHz = 0.0f;
                v.awayMix = 0.5f;
                v.outsideMs = 0.0f;
                v.dirWorld = Vec3{};
                v.primEntry = -1;
                v.primChallengeMs = 0.0f;
                v.ownSend.Start( -1.0f );
                v.nearSend.Start( 0.0f );
                v.ownBus = v.nearBus = -1;
                v.early.Start();
                v.earlyUsed = false;
                v.earlyTail = 0;
                v.farShare = 0.0f;
                v.farDry = v.farBounce = 1.0f;
                v.farGive = -1.0f;
                v.delaySamples = 0;
                if ( c.play.speedOfSoundDelay )
                {
                    const float metres = UnitsToMetres( std::sqrt( Dot( v.position - m_listener.position, v.position - m_listener.position ) ) );
                    v.delaySamples = int64_t( metres / kSpeedOfSound * float( m_config.sampleRate ) );
                }
                iplDirectEffectReset( v.direct );
                iplBinauralEffectReset( v.binaural );
                break;
            }
            case CommandType::Update:
            {
                if ( c.slot >= m_voices.size() ) break;
                Voice& v = *m_voices[ c.slot ];
                if ( !v.active || v.generation != c.generation ) break;
                if ( !v.params.attached && !c.keepMotion )
                {
                    v.position = c.position;
                    v.velocity = c.velocity;
                }
                if ( !c.keepVolume ) v.volume = c.volume;
                if ( !c.keepPitch ) v.pitch = c.pitch;
                if ( !c.keepMotion ) v.inWater = c.inWater;
                break;
            }
            case CommandType::Stop:
            {
                if ( c.slot >= m_voices.size() ) break;
                Voice& v = *m_voices[ c.slot ];
                if ( !v.active || v.generation != c.generation || v.fadeFlush > 0 ) break;   // already faded to 0
                // Every fade ramps to 0, a fade of 0 over kAntiClickSeconds (round 11: a cut clicked).
                const float step = float( m_config.frameSize ) / ( std::max( c.fadeSeconds, kAntiClickSeconds ) * float( m_config.sampleRate ) );
                if ( c.stopNow )
                {
                    // Stolen: at once. Still in flight, it was never heard: just free it.
                    v.stopPending = false;
                    if ( v.delaySamples >= m_config.frameSize ) ReleaseVoice( v );
                    else v.fadeStep = std::max( v.fadeStep, step );
                    break;
                }
                if ( v.stopPending ) break;   // a stop is already on its way
                // A stop travels at the speed of sound (round 11): a far sound that is stopped or
                // replaced at its source keeps playing here for as long as the stop takes to reach
                // you (distance / 343 m/s, counted from now, in flight or not), so a replaced shot
                // plays for the gap between shots and a loop keeps its last D seconds.
                int64_t hold = 0;
                if ( v.params.speedOfSoundDelay && !v.params.attached )
                {
                    const Vec3 d = v.position - m_listener.position;
                    hold = int64_t( UnitsToMetres( std::sqrt( Dot( d, d ) ) ) / kSpeedOfSound * float( m_config.sampleRate ) );
                }
                if ( hold > 0 )
                {
                    v.stopPending = true;
                    v.stopHold = hold;
                    v.stopFade = c.fadeSeconds;
                }
                else
                    v.fadeStep = std::max( v.fadeStep, step );
                break;
            }
            case CommandType::StopAll:
                for ( auto& v : m_voices )
                    if ( v->active ) ReleaseVoice( *v );
                break;
            case CommandType::Listener:
                m_listener = c.listener;
                m_listenerInWater = c.inWater;
                break;
            case CommandType::Ring:
            {
                if ( c.deafEnd )
                {
                    // Respawned: hearing back over a moment, from wherever it is now.
                    if ( m_deafActive ) { m_deafEnding = true; m_deafEndRate = float( m_config.frameSize ) / ( c.deaf.recovery * float( m_config.sampleRate ) ); }
                    break;
                }
                // A new blast while deaf: whichever leaves you deaf longer, the deeper and the louder
                // tone. One that comes while the bang is still being heard just joins it.
                DeafParams next = c.deaf;
                if ( m_deafActive )
                {
                    const double past = std::max( 0.0, m_deafSeconds - kDeafOnset - kDeafFall );
                    const double silenceLeft = std::max( 0.0, double( m_deaf.silence ) - past );
                    const double recoveryLeft = std::min( double( m_deaf.recovery ), double( m_deaf.recovery ) + double( m_deaf.silence ) - past );
                    next.silence = std::max( next.silence, float( silenceLeft ) );
                    next.recovery = std::max( next.recovery, float( recoveryLeft ) );
                    next.depth = std::max( next.depth, m_deaf.depth );
                    next.tone = std::max( next.tone, m_deaf.tone );
                    if ( m_deafSeconds < kDeafOnset )
                    {
                        m_deaf = next;   // keep its own start
                        break;
                    }
                }
                // The bang itself is heard for a moment, but only as well as you hear right now (until
                // beta13 a second one gave all your hearing back for 0.15 s).
                m_deafFrom[ 0 ] = m_deafActive ? m_hearApplied[ 0 ] : 1.0f;
                m_deafFrom[ 1 ] = m_deafActive ? m_hearApplied[ 1 ] : 1.0f;
                m_deafToneFrom = m_deafActive && next.tone > 1e-3f ? std::min( 1.0f, m_ringShared.load( std::memory_order_relaxed ) / next.tone ) : 0.0f;
                m_deaf = next;
                m_deafActive = true;
                m_deafEnding = false;
                m_deafEndProgress = 0.0f;
                m_deafSeconds = 0.0;
                break;
            }
            case CommandType::Bodies:
                m_bodyCount = std::min( c.bodyCount, kMaxBodies );
                for ( int i = 0; i < m_bodyCount; i++ ) m_bodies[ i ] = c.bodies[ i ];
                break;
            case CommandType::Settings:
                m_settings = c.settings;
                break;
            case CommandType::Pause:
                m_paused = c.paused;
                break;
            case CommandType::Spoil:
            {
                if ( c.slot >= m_voices.size() ) break;
                Voice& v = *m_voices[ c.slot ];
                if ( v.active && v.generation == c.generation ) v.volume = std::numeric_limits<float>::quiet_NaN();
                // ... and what a bad sample may have left in the room reverbs' last filter.
                for ( int k = 0; m_roomBuses && k < kRoomBuses; k++ ) m_roomBuses[ size_t( k ) ].ears.l = std::numeric_limits<float>::quiet_NaN();
                break;
            }
            case CommandType::SoundMap:
            {
                // Another map (or none): every room reverb is free again. When one map replaces
                // another while playing (a finer bake, the host's: round 12, D2), the tails ringing
                // now move to the retiring buses and fade out over kRetireSeconds instead of
                // stopping dead (retiring buses never look up their old room).
                // Your own room's tail goes first (it is the loudest), then the others in order.
                int moved = 0;
                if ( m_regions && c.regions && m_roomBuses )
                    for ( int pass = 0; pass < 2; pass++ )
                    for ( int k = 0; k < kRoomBuses && moved < kRetireBuses; k++ )
                    {
                        RoomBus& b = m_roomBuses[ size_t( k ) ];
                        if ( b.region < 0 || b.reverb.Silent() || ( pass == 0 ) != ( b.region == m_blockRegion ) ) continue;
                        RoomBus& ret = m_roomBuses[ size_t( kRoomBuses + moved ) ];
                        std::swap( ret.reverb, b.reverb );
                        ret.ears = b.ears;
                        ret.region = b.region;
                        ret.from = b.from;
                        ret.area = b.area;
                        ret.hasFrom = b.hasFrom;
                        ret.own = b.own;
                        ret.appliedGain = b.appliedGain;
                        ret.retiring = true;
                        ret.retireGain = 1.0f;
                        if ( ret.binaural ) iplBinauralEffectReset( ret.binaural );
                        moved++;
                    }
                m_regions = c.regions;
                m_regionCount = c.regions ? c.regionCount : 0;
                for ( int k = 0; m_roomBuses && k < kRoomBuses + kRetireBuses; k++ )
                {
                    if ( k >= kRoomBuses && k < kRoomBuses + moved ) continue;   // a tail fading out
                    RoomBus& b = m_roomBuses[ size_t( k ) ];
                    b.region = -1;
                    b.hasFrom = false;
                    b.own = -1.0f;
                    b.retiring = false;
                }
                m_lastBlockRegion = -1;
                break;
            }
            }
        }
    }

    void Engine::ReleaseVoice( Voice& v )
    {
        v.active = false;
        v.data = nullptr;
        m_freedSlots->Push( v.slot );   // capacity >= slot count, cannot fail
        m_activeVoices--;
    }

    void Engine::Render( float* interleavedStereo, int frames )
    {
        const int block = m_config.frameSize;
        while ( frames > 0 )
        {
            if ( m_pendingFrames == 0 )
            {
                const auto t0 = std::chrono::steady_clock::now();
                ProcessCommands();
                RenderBlock( m_mixL.data(), m_mixR.data() );
                for ( int i = 0; i < block; i++ )
                {
                    m_pending[ size_t( i ) * 2 ] = m_mixL[ i ];
                    m_pending[ size_t( i ) * 2 + 1 ] = m_mixR[ i ];
                }
                m_pendingFrames = block;

                const double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
                const double budget = 1000.0 * block / m_config.sampleRate;
                m_lastBlockMs = ms;
                if ( ms > m_maxBlockMs.load() ) m_maxBlockMs = ms;
                if ( ms > budget ) m_lateBlocks++;
                m_blocks++;
            }

            const int n = std::min( frames, m_pendingFrames );
            const size_t offset = size_t( block - m_pendingFrames ) * 2;
            std::memcpy( interleavedStereo, &m_pending[ offset ], size_t( n ) * 2 * sizeof( float ) );
            interleavedStereo += size_t( n ) * 2;
            frames -= n;
            m_pendingFrames -= n;
        }
    }

    void Engine::RenderBlock( float* left, float* right )
    {
        const int block = m_config.frameSize;
        std::fill( left, left + block, 0.0f );
        std::fill( right, right + block, 0.0f );

        // Pausing fades the output over one block instead of cutting it (no click), then
        // freezes the voices until resumed.
        const float pauseTarget = m_paused ? 0.0f : 1.0f;
        if ( m_pauseGain == 0.0f && pauseTarget == 0.0f )
        {
            // The limiter looks ahead: what it still holds comes out now (cut, it clicked, and came
            // out on resuming).
            if ( m_pauseFlush > 0 ) { m_pauseFlush--; m_limiter.Process( left, right, block ); }
            return;
        }
        m_pauseFlush = 2;

        const bool reverb = m_reflections && m_reflections->Active();
        if ( reverb )
        {
            m_reflections->BeginBlock();
            std::fill( m_send.begin(), m_send.end(), 0.0f );
            std::fill( m_farSend.begin(), m_farSend.end(), 0.0f );
            for ( auto& b : m_spotSend ) std::fill( b.begin(), b.end(), 0.0f );
        }
        // PBS 2: the room reverbs take the voices' sends; your own room always has one. They follow
        // the reverb settings (on/off, loudness).
        m_roomLevel = m_reflections ? ( m_reflections->Enabled() ? std::max( 0.0f, m_reflections->Level() ) : 0.0f ) : 1.0f;
        const bool mapped = m_regions != nullptr && m_roomBuses != nullptr && ( m_roomLevel > 0.0f || m_roomLevelApplied > 0.0f );
        m_blockRegion = -1;
        int listenerRegion = -1;
        if ( m_regions )
        {
            const int r = m_occlusion ? m_occlusion->ListenerRegion() : -1;
            listenerRegion = r >= 0 && r < m_regionCount ? r : -1;
            // Rooms are told apart by their reverb: the pieces of one hallway are one room here.
            m_blockRegion = listenerRegion >= 0 ? m_regions[ listenerRegion ].bus : -1;
        }
        if ( mapped )
        {
            for ( int k = 0; k < kRoomBuses; k++ )
            {
                RoomBus& b = m_roomBuses[ size_t( k ) ];
                std::fill( b.send.begin(), b.send.end(), 0.0f );
                b.fed = false;
                b.asked = 0.0f;
                b.fromWeight = 0.0f;
            }
            RoomBusFor( m_blockRegion, 0.0f );   // your own always gets one
            // You walked into another room (round 11): the room you left is heard from where you
            // left it, the doorway you just went through (you stand in it now), instead of from
            // whatever opening a sound last used, while its tail goes from all round you to there.
            if ( m_blockRegion != m_lastBlockRegion && m_lastBlockRegion >= 0 )
            {
                for ( int k = 0; k < kRoomBuses; k++ )
                {
                    RoomBus& b = m_roomBuses[ size_t( k ) ];
                    if ( b.region != m_lastBlockRegion ) continue;
                    if ( !b.hasFrom ) b.area = 2.0f;   // a doorway
                    b.from = m_listener.position;
                    b.hasFrom = true;
                    b.appliedGain = -1.0f;
                }
            }
        }
        m_earlyNow = mapped && m_occlusion && m_settings.earlyLevel > 0.0f;
        m_earlyBus.Begin();
        m_lastBlockRegion = m_blockRegion;
        m_listenerRegionShared.store( listenerRegion, std::memory_order_relaxed );
        for ( auto& v : m_voices )
            if ( v->active ) RenderVoice( *v, left, right );
        {
            double dry[ 2 ] = { 0.0, 0.0 };
            for ( int i = 0; i < block; i++ ) { dry[ 0 ] += double( left[ i ] ) * left[ i ]; dry[ 1 ] += double( right[ i ] ) * right[ i ]; }
            m_meter[ 0 ].store( m_meter[ 0 ].load( std::memory_order_relaxed ) + dry[ 0 ], std::memory_order_relaxed );
            m_meter[ 1 ].store( m_meter[ 1 ].load( std::memory_order_relaxed ) + dry[ 1 ], std::memory_order_relaxed );
            m_meter[ 4 ].store( m_meter[ 4 ].load( std::memory_order_relaxed ) + block, std::memory_order_relaxed );
        }
        // Wind in your ears: noise, low and rumbling at walking pace, brighter and louder fast,
        // with slow gusts. Different in each ear.
        if ( m_settings.wind > 0.001f )
        {
            const float w = std::min( 1.0f, m_settings.wind );
            const float cutoff = 150.0f + 1200.0f * w;
            const float a = 1.0f - std::exp( -6.2831853f * cutoff / float( m_config.sampleRate ) );
            const float b = 1.0f - std::exp( -6.2831853f * cutoff * 0.5f / float( m_config.sampleRate ) );
            float* outs[ 2 ] = { left, right };
            for ( int i = 0; i < block; i++ )
            {
                if ( ( i & 63 ) == 0 )
                {
                    m_windSeed = m_windSeed * 1664525u + 1013904223u;
                    const float target = float( m_windSeed >> 8 ) / float( 1 << 24 );
                    m_windGust += ( target - m_windGust ) * 0.02f;
                }
                for ( int ch = 0; ch < 2; ch++ )
                {
                    m_windSeed = m_windSeed * 1664525u + 1013904223u;
                    const float white = float( int( m_windSeed >> 9 ) - ( 1 << 22 ) ) / float( 1 << 22 );
                    float& s1 = m_windState[ ch * 2 ];
                    float& s2 = m_windState[ ch * 2 + 1 ];
                    s1 += a * ( white - s1 );
                    s2 += b * ( s1 - s2 );
                    outs[ ch ][ i ] += s2 * 2.0f * w * w * ( 0.6f + 0.4f * m_windGust );
                }
            }
        }
        if ( reverb || mapped )
        {
            if ( int( m_meterCopy[ 0 ].size() ) < block ) { m_meterCopy[ 0 ].resize( size_t( block ) ); m_meterCopy[ 1 ].resize( size_t( block ) ); }
            std::copy( left, left + block, m_meterCopy[ 0 ].begin() );
            std::copy( right, right + block, m_meterCopy[ 1 ].begin() );
            if ( mapped )
            {
                RenderRoomBuses( left, right );
                m_earlyBus.Render( m_listener, m_settings.hrtf, m_listenerInWater ? 0.35f : 1.0f, left, right );
            }
            else m_roomBusesShared.store( 0, std::memory_order_relaxed );
            if ( reverb )
            {
                const float* spots[ Reflections::kSpots ];
                for ( int k = 0; k < Reflections::kSpots; k++ ) spots[ k ] = m_spotSend[ k ].data();
                m_reflections->Process( m_send.data(), spots, m_farSend.data(), left, right, m_listener );
            }
            double wet[ 2 ] = { 0.0, 0.0 };
            for ( int i = 0; i < block; i++ )
            {
                const double l = double( left[ i ] ) - m_meterCopy[ 0 ][ size_t( i ) ];
                const double r = double( right[ i ] ) - m_meterCopy[ 1 ][ size_t( i ) ];
                wet[ 0 ] += l * l;
                wet[ 1 ] += r * r;
            }
            m_meter[ 2 ].store( m_meter[ 2 ].load( std::memory_order_relaxed ) + wet[ 0 ], std::memory_order_relaxed );
            m_meter[ 3 ].store( m_meter[ 3 ].load( std::memory_order_relaxed ) + wet[ 1 ], std::memory_order_relaxed );
        }

        // Before the volume, so how much it distorts doesn't depend on that.
        m_tone.Process( left, right, block, m_settings.tone, m_config.sampleRate );

        // Every gain change is ramped across the block: a jump (volume change, A/B switch,
        // focus mute) would otherwise be an audible click.
        const float masterTarget = m_settings.masterGain * m_settings.calibrationGain * pauseTarget;
        const float masterStart = m_masterApplied < 0.0f ? masterTarget : m_masterApplied;
        const float rampStep = ( masterTarget - masterStart ) / float( block );
        for ( int i = 0; i < block; i++ )
        {
            const float g = masterStart + rampStep * float( i + 1 );
            left[ i ] *= g;
            right[ i ] *= g;
        }
        m_masterApplied = masterTarget;
        m_pauseGain = pauseTarget;

        // Deafness (milestone 5): everything PBS plays, reverb included, split at 1 kHz into bass
        // and treble, each at its hearing gain (ramped across the block), under the ringing
        // tone. The tone is capped at ringToneLevel and follows the volume.
        if ( m_deafActive )
        {
            HearingNow h = HearingAt( m_deafSeconds, m_deaf );
            if ( m_deafSeconds < kDeafOnset + kDeafFall )
            {
                h.low = std::min( h.low, m_deafFrom[ 0 ] );
                h.high = std::min( h.high, m_deafFrom[ 1 ] );
                h.tone = std::max( h.tone, m_deafToneFrom );
            }
            m_deafSeconds += double( block ) / m_config.sampleRate;
            if ( m_deafEnding )
            {
                // Ending early: from where hearing was, straight back to normal.
                m_deafEndProgress = std::min( 1.0f, m_deafEndProgress + m_deafEndRate );
                const float t = m_deafEndProgress;
                h.low = m_hearApplied[ 0 ] + ( 1.0f - m_hearApplied[ 0 ] ) * t;
                h.high = m_hearApplied[ 1 ] + ( 1.0f - m_hearApplied[ 1 ] ) * t;
                h.tone *= 1.0f - t;
                h.done = t >= 1.0f;
            }
            if ( h.done && m_hearApplied[ 0 ] >= 0.9999f && m_hearApplied[ 1 ] >= 0.9999f && m_toneApplied <= 1e-5f )
            {
                m_deafActive = false;
                m_deafEnding = false;
                m_deafEndProgress = 0.0f;
            }
            const float a = Shelf::Coefficient( 1000.0f, m_config.sampleRate );
            const float lowStep = ( h.low - m_hearApplied[ 0 ] ) / float( block ), highStep = ( h.high - m_hearApplied[ 1 ] ) / float( block );
            const float toneTarget = std::min( m_settings.ringToneLevel, 0.126f ) * h.tone * m_deaf.tone * std::min( 1.0f, m_settings.masterGain ) * pauseTarget;
            const float toneStep = ( toneTarget - m_toneApplied ) / float( block );
            const double w0 = 6.283185307 * 3700.0 / m_config.sampleRate, w1 = 6.283185307 * 3707.0 / m_config.sampleRate;
            float* outs[ 2 ] = { left, right };
            for ( int ch = 0; ch < 2; ch++ )
            {
                float& st = m_ringShelfState[ ch ];
                const double w = ch == 0 ? w0 : w1;
                for ( int i = 0; i < block; i++ )
                {
                    float& x = outs[ ch ][ i ];
                    st += a * ( x - st );
                    const float lo = m_hearApplied[ 0 ] + lowStep * float( i + 1 ), hi = m_hearApplied[ 1 ] + highStep * float( i + 1 );
                    const float tone = m_toneApplied + toneStep * float( i + 1 );
                    x = lo * st + hi * ( x - st ) + tone * float( std::sin( m_ringPhase[ ch ] ) );
                    m_ringPhase[ ch ] += w;
                }
                m_ringPhase[ ch ] = std::fmod( m_ringPhase[ ch ], 6.283185307 );
            }
            m_hearApplied[ 0 ] = h.low;
            m_hearApplied[ 1 ] = h.high;
            m_toneApplied = toneTarget;
            m_ringShared.store( h.tone * m_deaf.tone, std::memory_order_relaxed );
            m_hearingShared.store( std::sqrt( h.low * h.high ), std::memory_order_relaxed );
        }
        else
        {
            m_ringShared.store( 0.0f, std::memory_order_relaxed );
            m_hearingShared.store( 1.0f, std::memory_order_relaxed );
        }
        if ( !AllFinite( left, block ) || !AllFinite( right, block ) )
        {
            // Round 14, the last guard: a non-finite sample never reaches the limiter or the device.
            std::fill( left, left + block, 0.0f );
            std::fill( right, right + block, 0.0f );
            m_nonFiniteBlocks++;
            ResetMixState();
        }
        m_limiter.Process( left, right, block );
        const float reduction = m_limiter.TakeMaxReductionDb();
        if ( reduction < m_limiterDb.load() ) m_limiterDb = reduction;
    }

    // Round 14: a block that wasn't finite was silenced; what fed it may have left a NaN in a filter or
    // a reverb's lines, where it would stay (every later block silenced too). All of it starts clean.
    void Engine::ResetMixState()
    {
        if ( m_reflections ) m_reflections->ResetAudio();
        m_tone.Reset();
        for ( int k = 0; m_roomBuses && k < kRoomBuses + kRetireBuses; k++ )
        {
            RoomBus& b = m_roomBuses[ size_t( k ) ];
            b.reverb.Reset();
            b.ears.Reset();
            if ( b.binaural ) iplBinauralEffectReset( b.binaural );
            // Where it is heard from follows its sends' energy, which may be NaN too.
            b.fromAcc = Vec3{};
            b.fromAccWeight = 0.0f;
            if ( !Finite( b.fromAvg ) || !std::isfinite( b.fromAvgWeight ) ) { b.fromAvg = Vec3{}; b.fromAvgWeight = 0.0f; }
            if ( !Finite( b.from ) ) { b.from = Vec3{}; b.hasFrom = false; }
            if ( !std::isfinite( b.own ) ) b.own = -1.0f;
            if ( !std::isfinite( b.appliedGain ) ) b.appliedGain = -1.0f;
            if ( !std::isfinite( b.retireGain ) ) b.retireGain = 0.0f;
        }
        m_earlyBus.Reset();
        for ( auto& v : m_voices )
        {
            v->early.Start();
            // Their sends' filters too: a NaN there would come back into the reverb with every block.
            v->ownSend.Start( -1.0f );
            v->nearSend.Start( 0.0f );
            for ( float& a : v->wallSend ) if ( !std::isfinite( a ) ) a = 0.0f;
            for ( auto& kind : v->wallAmp ) for ( float& a : kind ) if ( !std::isfinite( a ) ) a = 0.0f;
            if ( !std::isfinite( v->farShare + v->farDry + v->farBounce + v->farGive ) )
            {
                v->farShare = 0.0f;
                v->farDry = v->farBounce = 1.0f;
                v->farGive = -1.0f;
            }
        }
        m_ringShelfState[ 0 ] = m_ringShelfState[ 1 ] = 0.0f;
        for ( float& w : m_windState ) w = 0.0f;
        for ( auto& m : m_meter )
            if ( !std::isfinite( m.load( std::memory_order_relaxed ) ) ) m.store( 0.0, std::memory_order_relaxed );
    }

    void Engine::RenderVoice( Voice& v, float* left, float* right )
    {
        const int block = m_config.frameSize;

        // A stop on its way from the source (speed of sound, round 11): it counts down every block,
        // in flight or not; when it arrives the fade starts.
        if ( v.stopPending )
        {
            v.stopHold -= block;
            if ( v.stopHold <= 0 )
            {
                v.stopPending = false;
                v.fadeStep = std::max( v.fadeStep, float( block ) / ( std::max( v.stopFade, kAntiClickSeconds ) * float( m_config.sampleRate ) ) );
            }
        }

        // Speed-of-sound delay: wait whole blocks, then start part-way into one.
        int startOffset = 0;
        if ( v.delaySamples > 0 )
        {
            if ( v.delaySamples >= block )
            {
                v.delaySamples -= block;
                return;
            }
            startOffset = int( v.delaySamples );
            v.delaySamples = 0;
        }

        // Started behind something: the straight line alone (the estimate at the start) misses the
        // way round the corner and would play the sound's first moments far too muffled (a grenade
        // round a corner "sometimes" lost its bang). Wait for the occlusion thread's first result,
        // at most 60 ms; the way round is longer, so it would arrive that much later anyway. Started in
        // another room, it waits the same way for its travel through the rooms (round 14: worked out
        // on the occlusion thread, no longer in Play), so it starts from the doorway with its reverb.
        if ( v.awaitPath || v.awaitProp )
        {
            DirectPath first;
            if ( v.awaitPath && m_occlusion->Result( v.slot, v.generation, first ) )
            {
                v.pathTarget = v.pathApplied = first;
                v.usePath = true;
                v.awaitPath = false;
            }
            soundmap::Propagation travel;
            if ( v.awaitProp && m_occlusion->PropagationFor( v.slot, v.generation, travel ) )
            {
                v.prop = travel;
                v.hasProp = true;
                v.awaitProp = false;
            }
            else if ( v.awaitProp && !m_regions ) v.awaitProp = false;   // the sound map was taken away since: none will come
            if ( v.awaitPath || v.awaitProp )
            {
                if ( ++v.awaitBlocks * block < int( 0.06f * float( m_config.sampleRate ) ) ) return;
                v.awaitPath = v.awaitProp = false;
            }
        }

        // Fading (round 11): the gain for this block, so the block where it reaches 0 ramps all the
        // way to 0 (it used to end one step above it); then kTailBlocks on silence (end of life below).
        if ( v.fadeStep > 0.0f )
        {
            v.fadeGain -= v.fadeStep;
            if ( v.fadeGain <= 0.0f )
            {
                v.fadeGain = 0.0f;
                v.fadeStep = 0.0f;
                v.fadeFlush = kTailBlocks + 1;
            }
        }

        if ( v.params.attached )
        {
            v.position = m_listener.position + v.params.attachOffset;
            v.velocity = m_listener.velocity;
        }
        const IPLVector3 srcSA = ToSteamAudioPoint( v.position );
        const IPLVector3 lisSA = ToSteamAudioPoint( m_listener.position );
        const Vec3 toListener = m_listener.position - v.position;
        const float distUnits = std::sqrt( Dot( toListener, toListener ) );
        if ( !std::isfinite( distUnits ) )
        {
            // Round 14: never a non-finite place into the effects. The boundary refuses one, so this
            // can't happen; if it does, the voice ends rather than hold its slot unheard for good.
            ReleaseVoice( v );
            return;
        }
        const float metres = UnitsToMetres( distUnits );
        const uint32_t flags = v.params.flags;

        // Doppler from the radial velocities (not for '>' files, which carry their own).
        float doppler = 1.0f;
        if ( m_settings.dopplerAmount > 0.0f && distUnits > 1.0f && !( flags & ( SOUND_DOPPLERSTEREO | SOUND_OWNDOPPLER ) ) )
        {
            const Vec3 u = toListener * ( 1.0f / distUnits );   // source -> listener
            const float sourceToward = UnitsToMetres( Dot( v.velocity, u ) );
            const float listenerAway = UnitsToMetres( Dot( m_listener.velocity, u ) );
            float ratio = ( kSpeedOfSound - listenerAway ) / std::max( 1.0f, kSpeedOfSound - sourceToward );
            ratio = std::clamp( ratio, 0.5f, 2.0f );
            doppler = 1.0f + ( ratio - 1.0f ) * m_settings.dopplerAmount;
        }
        const double step = double( std::max( 0.01f, v.pitch * doppler ) );

        // '^' files: left channel near, right channel far, crossfaded by distance.
        float farWeight = 0.0f;
        if ( ( flags & SOUND_DISTVARIANT ) && v.data->channels == 2 )
        {
            const float range = AudibleRangeMetres( v.params.level, m_settings.distance );
            const float a = range * 0.1f, b = range * 0.5f;
            float t = std::isfinite( range ) ? std::clamp( ( metres - a ) / std::max( 0.01f, b - a ), 0.0f, 1.0f ) : 0.0f;
            farWeight = t * t * ( 3.0f - 2.0f * t );
        }

        // '>' files: the left channel is the sound coming at you, the right one going away.
        if ( ( flags & SOUND_DOPPLERSTEREO ) && v.data->channels == 2 )
        {
            const float toward = distUnits > 1.0f ? UnitsToMetres( Dot( v.velocity - m_listener.velocity, toListener * ( 1.0f / distUnits ) ) ) : 0.0f;
            const float target = std::clamp( 0.5f - toward / 16.0f, 0.0f, 1.0f );
            v.awayMix = v.appliedGain < 0.0f ? target : v.awayMix + ( target - v.awayMix ) * ( 1.0f - std::exp( -float( block ) / ( 0.06f * float( m_config.sampleRate ) ) ) );
        }

        // Fill the mono input.
        float* in = v.in.data[ 0 ];
        const SoundData& d = *v.data;
        const int64_t frames = d.frames;
        const int ch = d.channels;
        const float* s = d.samples.data();

        // Files with a loop (cue or smpl) loop like Source does; params.loop forces looping the
        // whole file (used by the test emitter for files without loop points).
        // params.once: neither (GMod's own file channels, cl_files.lua).
        const bool fileLoops = d.Loops() && !v.params.once;
        const bool loops = v.params.loop || fileLoops;
        const int64_t loopStart = fileLoops ? d.loopStart : 0;
        const int64_t loopEnd = fileLoops ? d.loopEnd : frames;
        const int64_t loopLen = std::max<int64_t>( 1, loopEnd - loopStart );

        auto sampleAt = [ & ]( int64_t f ) -> float
        {
            if ( f < 0 ) return 0.0f;
            if ( loops && f >= loopEnd ) f = loopStart + ( f - loopStart ) % loopLen;
            else if ( f >= frames ) return 0.0f;
            if ( ch == 1 ) return s[ f ];
            const float l = s[ f * 2 ], r = s[ f * 2 + 1 ];
            if ( flags & SOUND_DISTVARIANT ) return l * ( 1.0f - farWeight ) + r * farWeight;
            if ( flags & SOUND_DOPPLERSTEREO ) return l * ( 1.0f - v.awayMix ) + r * v.awayMix;
            return 0.5f * ( l + r );
        };

        for ( int i = 0; i < block; i++ )
        {
            if ( i < startOffset || v.sourceEnded )
            {
                in[ i ] = 0.0f;
                continue;
            }
            const int64_t i0 = int64_t( std::floor( v.cursor ) );
            const float t = float( v.cursor - double( i0 ) );
            in[ i ] = Hermite( sampleAt( i0 - 1 ), sampleAt( i0 ), sampleAt( i0 + 1 ), sampleAt( i0 + 2 ), t );
            if ( v.joinLeft > 0 ) in[ i ] *= 1.0f - float( v.joinLeft-- ) / float( JoinSamples( m_config.sampleRate ) );
            v.cursor += step;
            if ( loops && v.cursor >= double( loopEnd ) )
                v.cursor = double( loopStart ) + std::fmod( v.cursor - double( loopStart ), double( loopLen ) );
            else if ( !loops && v.cursor >= double( frames ) )
                v.sourceEnded = true;
        }

        // The sound's own tone: physics impacts heavier (more low end) or sharper (more highs).
        if ( v.params.lowShelfDb != 0.0f ) v.toneLow.Process( in, block, Shelf::Coefficient( kLowShelfHz, m_config.sampleRate ), v.params.lowShelfDb, false );
        if ( v.params.highShelfDb != 0.0f ) v.toneHigh.Process( in, block, Shelf::Coefficient( kHighShelfHz, m_config.sampleRate ), v.params.highShelfDb, true );

        // Water and closed vehicles (plan A10): sound crossing the water surface loses most of its
        // level and highs. With your head under water everything is dull, sounds in the water too:
        // ears hear through the skull there (test drop 7: "not everything is muffled underwater").
        // In a closed vehicle, sounds from outside it (further than 3 m) are muffled.
        float mediumDb = 0.0f, mediumHighDb = 0.0f, mediumHz = 3500.0f;
        if ( v.params.level > 0 || m_listenerInWater )
        {
            if ( m_listenerInWater && !v.inWater ) { mediumDb = -15.0f; mediumHighDb = -30.0f; mediumHz = 600.0f; }
            else if ( m_listenerInWater ) { mediumDb = -3.0f; mediumHighDb = -24.0f; mediumHz = 800.0f; }
            else if ( v.inWater ) { mediumDb = -15.0f; mediumHighDb = -24.0f; mediumHz = 700.0f; }
            const float cabin = std::clamp( m_settings.cabinMuffle, 0.0f, 1.0f );
            if ( cabin > 0.0f && !v.params.cabinExempt && distUnits > 120.0f )
            {
                mediumDb -= 8.0f * cabin;
                mediumHighDb = std::min( mediumHighDb, -18.0f * cabin );
                mediumHz = std::min( mediumHz, 1500.0f );
            }
        }
        // Over about 30 ms (until beta13 at once: diving, surfacing and getting into a car clicked).
        {
            const bool first = v.mediumLogHz <= 0.0f;
            const float ease = first ? 1.0f : 1.0f - std::exp( -float( block ) / ( 0.03f * float( m_config.sampleRate ) ) );
            v.mediumDb += ( mediumDb - v.mediumDb ) * ease;
            const float before = first ? mediumHighDb : v.mediumHighDb;
            v.mediumHighDb += ( mediumHighDb - v.mediumHighDb ) * ease;
            // With nothing to muffle any more the filter only fades out where it is.
            if ( first ) v.mediumLogHz = std::log( mediumHz );
            else if ( mediumHighDb != 0.0f ) v.mediumLogHz += ( std::log( mediumHz ) - v.mediumLogHz ) * ease;
            if ( first ) v.mediumDb = mediumDb, v.mediumHighDb = mediumHighDb;
            if ( before < -0.01f || v.mediumHighDb < -0.01f )
                v.medium.Process( in, block, Shelf::Coefficient( std::exp( v.mediumLogHz ), m_config.sampleRate ), before, v.mediumHighDb, true );
        }
        const float mediumGain = std::pow( 10.0f, v.mediumDb / 20.0f );

        // Ground effect: over soft ground at a distance, the middle tones cancel (Lua's estimate). For as
        // much of the sound as you see: what a building or a hill takes has the ground's part in it.
        if ( v.params.groundDipDb < -0.1f )
        {
            const float seen = v.usePath ? std::clamp( v.pathApplied.occlusion, 0.0f, 1.0f ) : 1.0f;
            v.ground.Process( in, block, 500.0f, 0.7f, std::max( -15.0f, v.params.groundDipDb ) * seen, m_config.sampleRate );
        }

        // People and NPCs in the way: each takes about 3 dB of treble (up to 9), eased.
        float bodyTarget = 0.0f;
        if ( m_settings.bodyBlock > 0.0f && m_bodyCount > 0 && !v.params.attached && distUnits > 48.0f )
        {
            int crossed = 0;
            for ( int b = 0; b < m_bodyCount && crossed < 3; b++ )
            {
                const Body& body = m_bodies[ b ];
                // The sound's own body, or yours, doesn't count.
                const Vec3 axis = body.top - body.bottom;
                const float axisLen2 = std::max( 1.0f, Dot( axis, axis ) );
                auto distToAxis = [ & ]( Vec3 p )
                {
                    const float t = std::clamp( Dot( p - body.bottom, axis ) / axisLen2, 0.0f, 1.0f );
                    const Vec3 d = p - ( body.bottom + axis * t );
                    return std::sqrt( Dot( d, d ) );
                };
                if ( distToAxis( v.position ) < body.radius + 24.0f || distToAxis( m_listener.position ) < body.radius + 24.0f ) continue;
                // Closest approach of the line listener -> sound to the body's axis (sampled).
                float best = 1e9f;
                for ( int k = 1; k < 16; k++ )
                {
                    const Vec3 p = m_listener.position + ( v.position - m_listener.position ) * ( float( k ) / 16.0f );
                    best = std::min( best, distToAxis( p ) );
                }
                if ( best < body.radius ) crossed++;
            }
            bodyTarget = -3.0f * float( crossed ) * std::min( 1.0f, m_settings.bodyBlock );
        }
        v.bodyDb += ( bodyTarget - v.bodyDb ) * 0.3f;
        if ( v.bodyDb < -0.05f ) v.bodyShelf.Process( in, block, Shelf::Coefficient( 2000.0f, m_config.sampleRate ), v.bodyDb, true );
        // Round 14: a signal that isn't finite here (past the boundary's checks) ends the voice before
        // it feeds a reverb or an effect; its slot gets a new direct effect with its next sound.
        if ( !AllFinite( in, block ) )
        {
            if ( m_poisoned ) m_poisoned[ v.slot ].store( true, std::memory_order_release );
            ReleaseVoice( v );
            return;
        }

        // Distance attenuation (our model) and air absorption (Steam Audio's default model).
        IPLDirectEffectParams direct{};
        direct.flags = IPL_DIRECTEFFECTFLAGS_APPLYDISTANCEATTENUATION;
        // Distance, volume and fade are applied here with a ramp across the block, so moving
        // sources and volume changes don't step; Steam Audio only applies air absorption.
        const float distanceGain = DistanceGain( metres, v.params.level, m_settings.distance );

        // Reverb send: every sound feeds the room around the listener. It falls off half as
        // fast with distance as the direct sound (a far sound still fills a hall), and a
        // blocked sound feeds it through the wall's transmission, less muffled than direct.
        // What gets past the obstacles, per band: through the walls, plus round the corners
        // (bending), the latter quieter by its longer way. Energies add. bendShare: how much of it
        // comes round the corner.
        float blocked[ 3 ];
        float bendShare = 0.0f;
        auto blockedPart = [ & ]( bool withBend )
        {
            float extra = 0.0f;
            if ( withBend && v.pathApplied.bent && v.pathApplied.bendLength > 0.0f && distanceGain > 1e-6f )
                extra = std::min( 1.0f, DistanceGain( UnitsToMetres( v.pathApplied.bendLength ), v.params.level, m_settings.distance ) / distanceGain );
            bendShare = 0.0f;
            for ( int k = 0; k < 3; k++ )
            {
                const float t = v.pathApplied.transmission[ k ], b = v.pathApplied.bend[ k ] * extra;
                blocked[ k ] = std::min( 1.0f, std::sqrt( t * t + b * b ) );
                if ( k == 1 && blocked[ 1 ] > 1e-6f ) bendShare = ( b * b ) / ( blocked[ 1 ] * blocked[ 1 ] );
            }
        };
        blockedPart( true );

        // PBS 2: the sound map's view of this sound (the latest from the occlusion thread; its
        // start was worked out when it began).
        const bool mapped = m_regions != nullptr && v.params.level > 0;
        const bool roomSends = mapped && m_roomBuses && ( m_roomLevel > 0.0f || m_roomLevelApplied > 0.0f );
        if ( mapped && m_occlusion )
        {
            soundmap::Propagation latest;
            if ( m_occlusion->PropagationFor( v.slot, v.generation, latest ) )
            {
                // Outside the map (up in an aircraft, noclip): not for a moment's flicker at its edge,
                // but after a quarter of a second its last way through the rooms is over.
                v.outsideMs = latest.valid ? 0.0f : v.outsideMs + 1000.0f * float( block ) / float( m_config.sampleRate );
                if ( latest.valid || !v.hasProp || v.outsideMs > 250.0f )
                {
                    v.prop = latest;
                    v.hasProp = true;
                    v.elsewhere = false;
                }
            }
        }
        const bool hasProp = mapped && v.hasProp && v.prop.valid && v.prop.sourceRegion < m_regionCount && v.prop.listenerRegion < m_regionCount;

        if ( m_reflections && m_reflections->Active() && v.params.level > 0 && !( flags & SOUND_DRYMIX ) )
        {
            float through = 1.0f;
            if ( v.usePath )
            {
                const float t = std::max( { blocked[ 0 ], blocked[ 1 ], blocked[ 2 ] } );
                through = v.pathApplied.occlusion + ( 1.0f - v.pathApplied.occlusion ) * std::sqrt( std::max( 0.0f, t ) );
            }
            // Under water the rooms' reverb (in the air) is mostly gone.
            const float medium = mediumGain * ( m_listenerInWater ? 0.15f : 1.0f );
            if ( !mapped )
            {
                // Reverb spots (experimental): a sound starting near one feeds it instead, reverberated
                // from where it is; the walls between are in that simulation, so no transmission here.
                if ( v.reverbSpot == -2 ) v.reverbSpot = m_reflections->SpotFor( v.position );
                if ( v.reverbSpot >= 0 && !m_reflections->SpotLive( v.reverbSpot ) ) v.reverbSpot = -1;
                float* bus = v.reverbSpot >= 0 ? m_spotSend[ size_t( v.reverbSpot ) ].data() : m_send.data();
                const float send = std::sqrt( distanceGain ) * v.volume * v.fadeGain * std::max( 0.0f, v.params.reverbSend * v.params.roomSend ) * medium * ( v.reverbSpot >= 0 ? 1.0f : through );
                const float sendStart = v.appliedSend < 0.0f ? send : v.appliedSend;
                const float sendStep = ( send - sendStart ) / float( block );
                for ( int i = 0; i < block; i++ ) bus[ i ] += in[ i ] * ( sendStart + sendStep * float( i + 1 ) );
                v.appliedSend = send;
            }
            // Far echo: loud sounds only (gunfire, explosions, hard impacts), whatever echo their
            // file has recorded; through the walls like the reverb.
            if ( v.params.level >= 100 )
            {
                const float far = std::sqrt( distanceGain ) * v.volume * v.fadeGain * std::max( 0.0f, v.params.roomSend ) * medium * through;
                const float farStart = v.appliedFar < 0.0f ? far : v.appliedFar;
                const float farStep = ( far - farStart ) / float( block );
                for ( int i = 0; i < block; i++ ) m_farSend[ size_t( i ) ] += in[ i ] * ( farStart + farStep * float( i + 1 ) );
                v.appliedFar = far;
            }
        }

        // The hall takes its share (beta15; distance.h, ShareWithRoom): a far sound hands part of itself to
        // the ringing of the room it is in. Only as much as you get back of it: all of it in the same room,
        // hardly any outside its open door; and behind a wall there is little to hand over, so a gun there
        // doesn't get louder. Counted from the gain without `full` (GameDistanceGain). Nothing for sounds
        // without direction or reverb, or without a sound map.
        float farSend = 1.0f;   // on its sends to the rooms (amplitude)
        const bool apart = hasProp && v.prop.sourceRegion != v.prop.listenerRegion;
        {
            float share = 0.0f, dry = 1.0f, bounce = 1.0f;                       // where they ease to
            float ringing = 0.0f, heard = 1.0f, arrives = 0.0f, plain = 0.0f;
            if ( roomSends && hasProp && v.prop.sourceRegion >= 0 && distanceGain > 1e-5f && !( flags & ( SOUND_DRYMIX | SOUND_OMNI ) ) && ( m_settings.farRoom > 0.0f || v.farShare > 0.0f ) )
            {
                const RegionAcoustic& room = m_regions[ v.prop.sourceRegion ];
                // (Without roomSend: a gun that points away hands over no less for it.)
                const float k = m_roomLevel * std::max( 0.0f, v.params.reverbSend ) * ( m_listenerInWater ? 0.15f : 1.0f );
                const float fade = DistanceFade( metres, v.params.level, m_settings.distance );
                plain = GameDistanceGain( metres, v.params.level, m_settings.distance );
                ringing = k * k * room.reverberant[ 1 ] * fade * fade;   // as you would hear it in there
                if ( apart )
                {
                    // What you do hear of it, all round you and from the opening, against that.
                    const float travel = v.prop.wayCount > 0 ? std::max( metres, UnitsToMetres( v.prop.ways[ 0 ].length ) ) : metres;
                    const float late = DistanceFade( travel, v.params.level, m_settings.distance ) / std::max( 1e-6f, fade );
                    const bool inside = m_blockRegion >= 0 && v.prop.listenerRegion >= 0;
                    heard = inside ? std::max( 0.0f, v.prop.reverberant[ 1 ] ) : 0.0f;
                    const int next = v.prop.neighborRegion;
                    if ( !v.prop.answers && next >= 0 && next < m_regionCount && ( !inside || m_regions[ next ].bus != m_regions[ v.prop.listenerRegion ].bus ) )
                    {
                        const Vec3 to = v.prop.entryCenter - m_listener.position;
                        const float away = UnitsToMetres( std::sqrt( Dot( to, to ) ) ), area = std::max( 0.05f, v.prop.entryArea );
                        const float boost = kOtherRoomsBase * std::max( 0.0f, m_settings.otherRooms );
                        heard += std::max( 0.0f, v.prop.neighborReverberant[ 1 ] * v.prop.entryPasses[ 1 ] ) * boost * boost * area / ( 12.566371f * std::max( away * away, area / 6.2831853f ) );
                    }
                    heard *= late * late / std::max( 1e-6f, room.reverberant[ 1 ] );
                }
                // What arrives of the sound itself against the open air (the arrivals further down, their
                // middle band): in sight, through the walls, and round the corner or by the openings.
                const float occl = v.usePath ? std::clamp( v.pathApplied.occlusion, 0.0f, 1.0f ) : 1.0f;
                const float seen = occl + ( 1.0f - occl ) * std::clamp( v.pathApplied.transmission[ 1 ], 0.0f, 1.0f );
                arrives = seen * seen;
                if ( !apart ) arrives += ( 1.0f - occl ) * ( 1.0f - occl ) * blocked[ 1 ] * blocked[ 1 ] * bendShare;
                else
                {
                    float ways = v.wayAmp[ 1 ] * v.wayAmp[ 1 ];   // (the last block's)
                    for ( int w = 0; v.appliedGain < 0.0f && w < v.prop.wayCount && w < 3; w++ )
                    {
                        const soundmap::Way& way = v.prop.ways[ w ];
                        const float g = WayGain( metres, UnitsToMetres( way.length ), UnitsToMetres( way.spread > 0.0f ? way.spread : way.length ), v.params.level, m_settings.distance )
                            * std::min( 1.0f, kOtherRoomsBase * std::max( 0.0f, m_settings.otherRooms ) * std::pow( 10.0f, -way.loss[ 1 ] / 20.0f ) );
                        ways += g * g;
                    }
                    arrives += ways / ( distanceGain * distanceGain );
                }
                arrives = std::min( 1.0f, arrives );
                const RoomShare taken = ShareWithRoom( metres, plain, fade, k * k * room.reverberant[ 1 ], room.reverbTime[ 1 ] * room.ring, m_settings.farRoom );
                share = taken.sound;
                bounce = taken.bounces;
                // (With `full` on the sound may be under that already: then it keeps what it has.)
                dry = std::min( 1.0f, plain / distanceGain * std::sqrt( std::max( 0.0f, 1.0f - std::min( 1.0f, heard ) * share ) ) );
            }
            const float ease = v.appliedGain < 0.0f ? 1.0f : 1.0f - std::exp( -float( block ) / ( 0.3f * float( m_config.sampleRate ) ) );
            const auto toward = [ ease ]( float& now, float target ) { now = std::fabs( target - now ) < 1e-4f ? target : now + ( target - now ) * ease; };
            toward( v.farShare, share );
            toward( v.farDry, dry );
            toward( v.farBounce, bounce );
            // As energy on top of what it rings with now, so a step into another room can't turn it up by
            // more than the sound itself gives. Where you hear more of the ringing than its own room has (a
            // sound out in the yard, you in the garage it makes ring), it is shared out over that.
            if ( v.farShare > 0.0f && ringing > 1e-12f )
                farSend = std::sqrt( 1.0f + arrives * plain * plain * v.farShare / ( std::max( 1.0f, heard ) * ringing ) );
        }

        // PBS 2: the room reverbs. The sound fills its room with reverberant energy, and each
        // opening passes some of it on (soundmap/propagation.h): what reaches your room rings all
        // round you; the room it comes in from rings too, heard from that opening. Out of hearing
        // range, nothing.
        float reverbHeard = 0.0f;   // its share of your room's reverb, the volume left out
        if ( roomSends && !( flags & SOUND_DRYMIX ) )
        {
            float ownEnergy = 0.0f, near3[ 3 ] = { 0.0f, 0.0f, 0.0f };
            int nearRegion = -1;
            float travel = metres;
            // Your room as this sound's travel has it. For a moment after you walk through a door that is
            // still the room you left (the worker finds your room first, then each sound's way to it):
            // the old room's send must not go into the new one, where it can be 30 dB too loud.
            const int ownBus = m_blockRegion >= 0 && hasProp && v.prop.listenerRegion >= 0 && v.prop.listenerRegion < m_regionCount ? m_regions[ v.prop.listenerRegion ].bus : m_blockRegion;
            if ( hasProp )
            {
                ownEnergy = v.prop.reverberant[ 1 ];
                if ( v.prop.neighborRegion >= 0 && v.prop.neighborRegion < m_regionCount && m_regions[ v.prop.neighborRegion ].bus != ownBus )
                {
                    nearRegion = v.prop.neighborRegion;
                    // Heard through the opening: a shut door there lets through only its share.
                    const float* room = m_regions[ nearRegion ].reverberant;
                    for ( int b = 0; b < 3; b++ )
                        near3[ b ] = std::sqrt( std::max( 0.0f, v.prop.neighborReverberant[ b ] * v.prop.entryPasses[ b ] * room[ 1 ] / std::max( 1e-6f, room[ b ] ) ) );
                }
                if ( v.prop.wayCount > 0 ) travel = std::max( travel, UnitsToMetres( v.prop.ways[ 0 ].length ) );
            }
            else if ( m_blockRegion >= 0 && !v.elsewhere )   // (in another room and its way not known yet, on a busy PC: nothing rings until it is)
            {
                ownEnergy = m_regions[ m_blockRegion ].reverberant[ 1 ];   // not in the map (inside a prop?): as if in your room
            }
            // A send goes on in the reverb it is in, also when that was your room and is now the next one
            // (or a hallway whose other door is the stronger now); in another reverb it fades in.
            const int nearBusId = nearRegion >= 0 ? m_regions[ nearRegion ].bus : -1;
            if ( ownBus != v.ownBus || nearBusId != v.nearBus )
            {
                if ( v.ownSend.gain >= 0.0f )
                {
                    const Voice::SendTone before[ 2 ] = { v.ownSend, v.nearSend };
                    const int was[ 2 ] = { v.ownBus, v.nearBus };
                    auto carry = [ & ]( Voice::SendTone& t, int bus )
                    {
                        for ( int k = 0; k < 2; k++ )
                            if ( bus >= 0 && was[ k ] == bus ) { t = before[ k ]; return; }
                        t.Start( 0.0f );
                    };
                    carry( v.ownSend, ownBus );
                    carry( v.nearSend, nearBusId );
                }
                v.ownBus = ownBus;
                v.nearBus = nearBusId;
            }
            const float medium = mediumGain * ( m_listenerInWater ? 0.15f : 1.0f );
            const float sendGain = std::max( 0.0f, v.params.reverbSend * v.params.roomSend ) * medium * DistanceFade( travel, v.params.level, m_settings.distance );
            const float base = v.volume * v.fadeGain * sendGain;
            // What rings in a room, per band (beta14, review 3's N8). The room's reverb already gives
            // each band its share of the room (a flat send comes out with the bass its long bass
            // ring has), so a sound that got in with less treble than one made in there would have is
            // sent by the difference: sqrt( e[ b ] * room[ 1 ] / room[ b ] ).
            auto sendTo = [ & ]( RoomBus* bus, const float ( &amp )[ 3 ], Voice::SendTone& t )
            {
                const float peak = std::isfinite( amp[ 0 ] + amp[ 1 ] + amp[ 2 ] ) ? std::max( { amp[ 0 ], amp[ 1 ], amp[ 2 ] } ) : 0.0f, low = std::min( { amp[ 0 ], amp[ 1 ], amp[ 2 ] } );
                ThreeBand tone{ amp[ 1 ], 0.0f, 0.0f };
                if ( peak < 1e-6f ) tone = { 0.0f, t.lowDb, t.highDb };   // it fades out in the tone it has
                else if ( low < peak * 0.98f ) tone = DesignThreeBand( amp, m_config.sampleRate );
                const float start = t.gain < 0.0f ? tone.gain : t.gain;
                if ( t.gain < 0.0f ) { t.lowDb = tone.lowDb; t.highDb = tone.highDb; }
                const float lowFrom = t.lowDb, highFrom = t.highDb;
                t.gain = tone.gain;
                t.lowDb = tone.lowDb;
                t.highDb = tone.highDb;
                if ( !bus || ( start < 1e-6f && tone.gain < 1e-6f ) ) return;
                const float step = ( tone.gain - start ) / float( block );
                float* x = m_sendTone.data();
                for ( int i = 0; i < block; i++ ) x[ i ] = in[ i ] * ( start + step * float( i + 1 ) );
                if ( std::fabs( lowFrom ) + std::fabs( tone.lowDb ) > 0.01f )
                    for ( Shelf& f : t.low ) f.Process( x, block, Shelf::Coefficient( 1000.0f, m_config.sampleRate ), lowFrom, tone.lowDb, false );
                if ( std::fabs( highFrom ) + std::fabs( tone.highDb ) > 0.01f )
                    for ( Shelf& f : t.high ) f.Process( x, block, Shelf::Coefficient( 5000.0f, m_config.sampleRate ), highFrom, tone.highDb, true );
                float* send = bus->send.data();
                for ( int i = 0; i < block; i++ ) send[ i ] += x[ i ];
                bus->fed = true;
                if ( peak > 0.0f ) bus->asked += ( amp[ 0 ] * amp[ 0 ] + amp[ 1 ] * amp[ 1 ] + amp[ 2 ] * amp[ 2 ] ) / 3.0f;
            };
            // Your room: the sound itself; a step's thump out of the ceiling, which rings in here as a
            // sound of that strength in here would (plan P3); and what the walls let through of the
            // next room's ringing, which builds up in yours (beta14, acoustics/wall_sound.h).
            {
                float own[ 3 ] = { 0.0f, 0.0f, 0.0f };
                if ( ownBus >= 0 && ownBus < m_regionCount )
                {
                    const float* room = m_regions[ ownBus ].reverberant;
                    const soundmap::WallSound& wall = v.prop.wall;
                    const bool heard = hasProp && wall.heard && v.prop.sourceRegion != v.prop.listenerRegion && !( flags & SOUND_OMNI );
                    const float ease = v.appliedGain < 0.0f ? 1.0f : 1.0f - std::exp( -float( block ) / ( float( m_config.sampleRate ) * 0.06f ) );
                    for ( int b = 0; b < 3; b++ )
                    {
                        const float straight = hasProp ? v.prop.reverberant[ b ] * room[ 1 ] / std::max( 1e-6f, room[ b ] ) : ownEnergy;
                        // (reverberant is 16 pi / A of your room, so a leak's share of it is that over 16 pi.)
                        const float through = heard ? v.prop.sourceRoomReverberant[ b ] * wall.leak[ b ] * room[ 1 ] / 50.265482f : 0.0f;
                        v.wallSend[ b ] += ( std::max( 0.0f, m_settings.wallSound ) * std::sqrt( std::max( 0.0f, through ) ) - v.wallSend[ b ] ) * ease;
                        const float thump = v.wallAmp[ 1 ][ b ] * v.wallAmp[ 1 ][ b ] * room[ 1 ];
                        own[ b ] = std::sqrt( std::max( 0.0f, straight ) * farSend * farSend + thump + v.wallSend[ b ] * v.wallSend[ b ] ) * base;
                    }
                }
                else v.wallSend[ 0 ] = v.wallSend[ 1 ] = v.wallSend[ 2 ] = 0.0f;
                sendTo( RoomBusFor( ownBus, 0.0f ), own, v.ownSend );
                reverbHeard = std::sqrt( std::max( 0.0f, ownEnergy ) * farSend * farSend + v.wallSend[ 1 ] * v.wallSend[ 1 ] ) * sendGain * m_roomLevel;
            }
            // (A room that answers a sound in yours does so as loud as it is, without the +3 dB.)
            // Nor does it take the sound's share for the room it is in (farSend).
            for ( float& a : near3 ) a *= base * ( v.prop.answers ? 1.0f : kOtherRoomsBase * farSend ) * std::max( 0.0f, m_settings.otherRooms );
            const float nearAmp = std::sqrt( ( near3[ 0 ] * near3[ 0 ] + near3[ 1 ] * near3[ 1 ] + near3[ 2 ] * near3[ 2 ] ) / 3.0f );
            RoomBus* nearBus = nearRegion >= 0 && ( nearAmp > 1e-5f || v.nearSend.gain > 1e-5f ) ? RoomBusFor( nearRegion, nearAmp ) : nullptr;
            if ( nearBus ) sendTo( nearBus, near3, v.nearSend );
            else v.nearSend.Start( 0.0f );   // fades in when it gets one
            if ( nearBus && nearAmp > 1e-9f )
            {
                // Where this voice's share comes in (round 11): its opening, crossed over to the room
                // behind it while you stand within half the opening's width (no direction at its plane).
                Vec3 point = v.prop.entryCenter;
                const Vec3 toEntry = v.prop.entryCenter - m_listener.position;
                const float dEntry = std::sqrt( Dot( toEntry, toEntry ) );
                const float half = std::max( 48.0f, v.prop.entryHalfWidth );
                if ( dEntry < half ) point = v.prop.entryVia + ( v.prop.entryCenter - v.prop.entryVia ) * ( dEntry / half );
                const float e = nearAmp * nearAmp;
                nearBus->fromAcc = nearBus->fromAcc + point * e;
                nearBus->fromAccWeight += e;
                if ( !nearBus->hasFrom ) nearBus->from = point;
                if ( nearAmp > nearBus->fromWeight )
                {
                    // The loudest still decides the opening's size.
                    nearBus->fromWeight = nearAmp;
                    nearBus->area = v.prop.entryArea;
                }
                nearBus->hasFrom = true;
            }
        }

        // The first bounces off the walls (beta10, acoustics/early_reflections.h), each from its own
        // side and as much later as its way is longer. The voice keeps its last moments from its start,
        // so a bounce the occlusion thread finds a few ms into a shot still has the shot's crack.
        float earlyHeard = 0.0f;
        const bool bounces = m_earlyNow && v.params.level > 0 && !( flags & ( SOUND_DRYMIX | SOUND_OMNI ) );
        if ( bounces || v.earlyUsed )
        {
            early::Paths paths;
            const bool have = bounces && m_occlusion->EarlyFor( v.slot, v.generation, paths );
            EarlyVoice::Block b;
            b.in = in;
            b.source = v.position;
            b.listener = m_listener.position;
            b.straight = metres;
            b.level = v.params.level;
            b.distance = &m_settings.distance;
            const float send = std::max( 0.0f, v.params.reverbSend * v.params.roomSend ) * mediumGain * ( m_listenerInWater ? 0.15f : 1.0f ) * m_settings.earlyLevel * m_roomLevel;
            // Far off they go with the room (ShareWithRoom): what they lose rings on in yours instead. Taken
            // from the bounces as they play, not from the sound as it is now: a shot is over by then.
            RoomBus* takes = v.farBounce < 1.0f && m_roomLevel > 1e-3f ? RoomBusFor( v.ownBus, 0.0f ) : nullptr;
            const float kept = takes ? v.farBounce : 1.0f;
            b.gain = v.volume * v.fadeGain * send * kept;
            b.air = m_settings.airAbsorption;
            if ( takes )
            {
                std::fill( m_sendTone.begin(), m_sendTone.end(), 0.0f );
                b.sum = m_sendTone.data();
            }
            earlyHeard = std::sqrt( v.early.Process( b, have ? &paths : nullptr, m_earlyBus ) ) * send;   // both parts
            v.earlyUsed = true;
            // (The reverb plays a sound as loud as it is sent, times the room level, which `send` has in it.)
            const float give = takes ? std::sqrt( std::max( 0.0f, 1.0f - kept * kept ) ) / ( kept * m_roomLevel ) : 0.0f;
            if ( takes && earlyHeard > 1e-5f )
            {
                const float from = v.farGive < 0.0f ? give : v.farGive, more = ( give - from ) / float( block );
                float* to = takes->send.data();
                for ( int i = 0; i < block; i++ ) to[ i ] += m_sendTone[ size_t( i ) ] * ( from + more * float( i + 1 ) );
                takes->fed = true;
            }
            v.farGive = give;
        }

        // Pathing: the blocked part of the sound (1 - occlusion) also arrives around the obstacle,
        // along the shortest baked path, from the direction it arrives from. Its loudness over
        // the path's length comes from the same distance model (a callback in the simulation).
        PathResult pathResult;
        const bool pathing = !mapped && m_reflections && v.path && v.params.level > 0 && m_reflections->PathResultFor( v.slot, v.generation, pathResult );
        const float pathGain = pathing ? v.volume * v.fadeGain * mediumGain * std::clamp( 1.0f - v.pathApplied.occlusion, 0.0f, 1.0f ) : 0.0f;
        const bool renderPath = v.path && ( pathGain > 1e-5f || v.appliedPathGain > 1e-5f );
        if ( renderPath )
        {
            const float pathStep = ( pathGain - v.appliedPathGain ) / float( block );
            for ( int i = 0; i < block; i++ ) v.pathIn.data[ 0 ][ i ] = in[ i ] * ( v.appliedPathGain + pathStep * float( i + 1 ) );
            if ( pathing ) std::copy( pathResult.sh, pathResult.sh + 4, v.pathSh );
        }

        // PBS 2, round 11 (stage 4): one coherent direction per sound. The sound's arrivals - line
        // of sight and through the walls, the bend round a corner, each way through the openings
        // from its own entry point, and the next room's reverb - are blended by energy into one dry
        // sound heard from one direction, rendered once (one direct effect, one binaural) instead of
        // a straight render plus a separate way render (directions.md section 4).
        const bool otherRoom = hasProp && v.prop.sourceRegion != v.prop.listenerRegion;
        const bool wayCandidate = hasProp && v.prop.wayCount > 0 && otherRoom && !( flags & SOUND_OMNI );
        direct.distanceAttenuation = 1.0f;
        direct.airAbsorption[ 0 ] = direct.airAbsorption[ 1 ] = direct.airAbsorption[ 2 ] = 1.0f;
        // Occlusion and transmission: the latest result from the occlusion thread, eased in over
        // about 60 ms so moving past a doorway doesn't step.
        if ( m_occlusion && v.params.level > 0 )
        {
            DirectPath latest;
            if ( !m_occlusion->WorldLoaded() ) v.pathTarget = DirectPath{};
            else if ( m_occlusion->Result( v.slot, v.generation, latest ) ) { v.pathTarget = latest; v.usePath = true; }
            const float a = 1.0f - std::exp( -float( block ) / ( float( m_config.sampleRate ) * 0.06f ) );
            // When a way round is lost just after it was found (the corner search flickers), ease the
            // bend down to the floor over 0.5 s instead of 60 ms so it doesn't step. A residual bend
            // still being applied means the loss was recent, so no extra per-voice state is needed.
            const float aSlow = 1.0f - std::exp( -float( block ) / ( float( m_config.sampleRate ) * 0.5f ) );
            v.pathApplied.occlusion += ( v.pathTarget.occlusion - v.pathApplied.occlusion ) * a;
            for ( int k = 0; k < 3; k++ )
            {
                v.pathApplied.transmission[ k ] += ( v.pathTarget.transmission[ k ] - v.pathApplied.transmission[ k ] ) * a;
                const float ab = ( !v.pathTarget.bent && v.pathApplied.bend[ k ] > 1e-3f ) ? aSlow : a;
                v.pathApplied.bend[ k ] += ( ( v.pathTarget.bent ? v.pathTarget.bend[ k ] : 0.0f ) - v.pathApplied.bend[ k ] ) * ab;
            }
            if ( v.pathTarget.bent )
            {
                v.pathApplied.bendLength = v.pathTarget.bendLength;
                v.pathApplied.bendFrom = v.pathTarget.bendFrom;
            }
            v.pathApplied.bent = v.pathTarget.bent || v.pathApplied.bend[ 1 ] > 1e-3f;
        }

        // The arrivals: a world-space unit direction (listener -> where it comes from), energy per
        // band, travel length (for precedence) and a steering weight. `dry` ones are rendered; the
        // next room's reverb only steers (its bus renders it).
        // focus: 1 from one point, less from something wide (a wall).
        struct Arrival { Vec3 dir; float e[ 3 ]; float length; float weight; bool dry; float focus = 1.0f; };
        Arrival arr[ 8 ];
        int na = 0;
        const bool audible = v.params.level > 0;
        // Before the occlusion thread's first result the straight sound is heard unblocked.
        const float occl = v.usePath ? std::clamp( v.pathApplied.occlusion, 0.0f, 1.0f ) : 1.0f;
        const Vec3 straightDir = distUnits > 1e-3f ? toListener * ( -1.0f / distUnits ) : Vec3{ 0.0f, 0.0f, 0.0f };
        {
            // Line of sight and through the walls: from the sound itself.
            Arrival& a = arr[ na++ ];
            a.dir = straightDir;
            a.length = std::max( 1.0f, distUnits );
            a.weight = 1.0f;
            a.dry = true;
            for ( int b = 0; b < 3; b++ )
            {
                const float amp = audible ? distanceGain * ( occl + ( 1.0f - occl ) * std::clamp( v.pathApplied.transmission[ b ], 0.0f, 1.0f ) ) : distanceGain;
                a.e[ b ] = amp * amp;
            }
        }
        // Round a corner (same room; between rooms the ways replace it; with baked pathing the path
        // effect below does it): its own arrival from the corner, so straight and bent add as
        // energies with no unit-vector average (no phantom between them, directions.md 2b).
        if ( audible && v.usePath && !pathing && !otherRoom && v.pathApplied.bent && v.pathApplied.bendLength > 0.0f && distanceGain > 1e-6f )
        {
            const float extra = std::min( 1.0f, DistanceGain( UnitsToMetres( v.pathApplied.bendLength ), v.params.level, m_settings.distance ) / distanceGain );
            const Vec3 to = v.pathApplied.bendFrom - m_listener.position;
            const float len = std::sqrt( Dot( to, to ) );
            if ( len > 1.0f )
            {
                Arrival& a = arr[ na++ ];
                a.dir = to * ( 1.0f / len );
                a.length = std::max( distUnits, v.pathApplied.bendLength );
                a.weight = 1.0f;
                a.dry = true;
                for ( int b = 0; b < 3; b++ )
                {
                    const float amp = distanceGain * ( 1.0f - occl ) * std::max( 0.0f, v.pathApplied.bend[ b ] ) * extra;
                    a.e[ b ] = amp * amp;
                }
            }
        }
        // The ways through the openings, each from its own entry point. Sound from other rooms
        // (setting, 3 dB over the physics by default) makes up for what the openings cost, never
        // more; a detour costs at least its spreading (WayGain). Within one opening half-width of the
        // entry the direction crosses over to the point the way comes through it from, so walking
        // through a doorway doesn't point anywhere.
        float wayTarget[ 3 ] = { 0.0f, 0.0f, 0.0f };
        int wayFirst = na;
        if ( wayCandidate && audible )
        {
            const float boost = kOtherRoomsBase * std::max( 0.0f, m_settings.otherRooms );
            const float straightLen = std::max( 1.0f, distUnits );
            for ( int w = 0; w < v.prop.wayCount && w < 3; w++ )
            {
                const soundmap::Way& way = v.prop.ways[ w ];
                // Loudness by how far it goes and spreads (the same, except through ducts, which guide
                // sound without spreading it: soundmap::DuctSpread) and by what the detour costs.
                const float g = WayGain( metres, UnitsToMetres( way.length ), UnitsToMetres( way.spread > 0.0f ? way.spread : way.length ), v.params.level, m_settings.distance );
                // A way that is the straight line itself (you see the sound through the doorway) is
                // already heard as such: only what is hidden of it comes this way, or it would count
                // twice (3 dB louder from the next room than from inside its own).
                const float beside = std::clamp( ( way.length / straightLen - 1.02f ) / 0.13f, 0.0f, 1.0f );
                const float share = 1.0f - occl * occl * ( 1.0f - beside );   // energies add up to the open sound's
                Arrival& a = arr[ na++ ];
                a.length = std::max( 1.0f, way.length );
                a.weight = 1.0f;
                a.dry = true;
                for ( int b = 0; b < 3; b++ )
                {
                    const float amp = g * std::min( 1.0f, boost * std::pow( 10.0f, -way.loss[ b ] / 20.0f ) );
                    a.e[ b ] = amp * amp * share;
                    wayTarget[ b ] += a.e[ b ];
                }
                Vec3 point = way.from;
                const Vec3 toFrom = way.from - m_listener.position;
                const float dFrom = std::sqrt( Dot( toFrom, toFrom ) );
                const float half = std::max( 48.0f, way.entryHalfWidth );
                if ( dFrom < half ) point = way.via + ( way.from - way.via ) * ( dFrom / half );
                const Vec3 to = point - m_listener.position;
                const float len = std::sqrt( Dot( to, to ) );
                a.dir = len > 1e-3f ? to * ( 1.0f / len ) : straightDir;
            }
        }
        const int wayEnd = na;
        // Less what its room takes of it (farDry above): the sound itself, whichever way it comes. What the
        // walls give off (next) is the room's ringing already.
        const float farKeeps = v.farDry * v.farDry;
        for ( int i = 0; farKeeps < 1.0f && i < wayEnd; i++ ) for ( float& e : arr[ i ].e ) e *= farKeeps;
        // The walls between (plan P3, acoustics/wall_sound.h), eased like the ways. The next room's
        // ringing, heard from the wall it drives: at the level its reverb has in there, less what the
        // wall takes. And for a step or an impact on the floor between, the thump it puts into it,
        // from the ceiling right under it.
        if ( audible )
        {
            const soundmap::WallSound& wall = v.prop.wall;
            // (In your own room only a step on a roof over you, out in the open: contact, never heard.)
            const float strength = hasProp && !( flags & SOUND_OMNI ) ? std::max( 0.0f, m_settings.wallSound ) : 0.0f;
            const float ease = v.appliedGain < 0.0f ? 1.0f : 1.0f - std::exp( -float( block ) / ( float( m_config.sampleRate ) * 0.06f ) );
            const Vec3 toContact = wall.contactFrom - m_listener.position;
            const float contactLen = std::sqrt( Dot( toContact, toContact ) );
            float target[ 2 ][ 3 ] = {};
            if ( strength > 0.0f && otherRoom && wall.heard && !( flags & SOUND_DRYMIX ) )
            {
                const float field = DistanceFade( metres, v.params.level, m_settings.distance ) * m_roomLevel * std::max( 0.0f, v.params.reverbSend * v.params.roomSend );
                for ( int b = 0; b < 3; b++ ) target[ 0 ][ b ] = strength * field * std::sqrt( std::max( 0.0f, v.prop.sourceRoomReverberant[ b ] * wall.share[ b ] ) );
            }
            if ( strength > 0.0f && wall.contact && ( flags & SOUND_CONTACT ) )
            {
                const float reach = DistanceGain( UnitsToMetres( contactLen ) + wall.contactAside, v.params.level, m_settings.distance );
                for ( int b = 0; b < 3; b++ ) target[ 1 ][ b ] = strength * reach * std::pow( 10.0f, -wall.contactLoss[ b ] / 20.0f );
            }
            for ( int kind = 0; kind < 2; kind++ )
            {
                float* now = v.wallAmp[ kind ];
                for ( int b = 0; b < 3; b++ ) now[ b ] += ( target[ kind ][ b ] - now[ b ] ) * ease;
                if ( std::max( { now[ 0 ], now[ 1 ], now[ 2 ] } ) < 1e-6f ) continue;
                Arrival& a = arr[ na++ ];
                const bool known = kind == 0 ? wall.heard : wall.contact && contactLen > 1.0f;   // else it is only fading
                a.dir = !known ? straightDir : kind == 0 ? wall.dir : toContact * ( 1.0f / contactLen );
                a.focus = kind == 0 && known ? wall.focus : 1.0f;
                a.length = std::max( 1.0f, distUnits ) * 1.1f;   // after the straight one: a room rings once the sound is out
                a.weight = 1.0f;
                a.dry = true;
                for ( int b = 0; b < 3; b++ ) a.e[ b ] = now[ b ] * now[ b ];
            }
        }
        // The next room's reverb, from its opening: steers a little (weight 0.5), at the level its
        // bus plays it (the same sum as the send and RenderRoomBuses). One that only answers says nothing
        // about where the sound is.
        if ( audible && hasProp && !v.prop.answers && v.prop.neighborRegion >= 0 && v.prop.neighborRegion < m_regionCount && m_regions[ v.prop.neighborRegion ].bus != m_blockRegion && m_roomLevel > 0.0f && v.params.reverbSend > 0.0f )
        {
            const Vec3 to = v.prop.entryCenter - m_listener.position;
            const float len = std::sqrt( Dot( to, to ) );
            if ( len > 48.0f )
            {
                const float travel = std::max( metres, v.prop.wayCount > 0 ? UnitsToMetres( v.prop.ways[ 0 ].length ) : 0.0f );
                const float fade = DistanceFade( travel, v.params.level, m_settings.distance );
                const float away = UnitsToMetres( len ), area = std::max( 0.05f, v.prop.entryArea );
                const float d2 = std::max( away * away, area / 6.2831853f );
                const float boost = kOtherRoomsBase * std::max( 0.0f, m_settings.otherRooms );
                Arrival& a = arr[ na++ ];
                a.dir = to * ( 1.0f / len );
                a.length = len;
                a.weight = 0.5f;
                a.dry = false;
                for ( int b = 0; b < 3; b++ )
                    a.e[ b ] = std::max( 0.0f, v.prop.neighborReverberant[ b ] * v.prop.entryPasses[ b ] ) * fade * fade * boost * boost * v.params.reverbSend * v.params.reverbSend * v.params.roomSend * v.params.roomSend
                        * m_roomLevel * m_roomLevel * area / ( 12.566371f * d2 ) * farSend * farSend;
            }
        }

        // The entry used for air absorption and tone: the previous one stays unless another is at
        // least 3 dB stronger for 200 ms (so close ways don't flutter the tone).
        float primLength = std::max( 1.0f, distUnits );
        if ( wayFirst < wayEnd )
        {
            int strongest = wayFirst, held = -1;
            for ( int i = wayFirst; i < wayEnd; i++ )
            {
                if ( arr[ i ].e[ 1 ] > arr[ strongest ].e[ 1 ] ) strongest = i;
                if ( v.prop.ways[ i - wayFirst ].entry == v.primEntry ) held = i;
            }
            if ( held < 0 ) { v.primEntry = v.prop.ways[ strongest - wayFirst ].entry; v.primChallengeMs = 0.0f; held = strongest; }
            else if ( strongest != held && arr[ strongest ].e[ 1 ] >= arr[ held ].e[ 1 ] * 1.9953f )
            {
                v.primChallengeMs += 1000.0f * float( block ) / float( m_config.sampleRate );
                if ( v.primChallengeMs >= 200.0f ) { v.primEntry = v.prop.ways[ strongest - wayFirst ].entry; v.primChallengeMs = 0.0f; held = strongest; }
            }
            else v.primChallengeMs = 0.0f;
            primLength = arr[ held ].length;
        }
        else
        {
            v.primEntry = -1;
            v.primChallengeMs = 0.0f;
        }

        // The direction: the energy-weighted sum of the arrivals (mid band), the shortest dry one
        // (the first to arrive) weighted x4 when it is within 15 dB of the strongest - precedence,
        // as in a real room. focus r = |sum| / sum: 1 one direction, ~0.3 two doors either side.
        float maxE = 0.0f, shortest = 1e30f;
        int first = -1;
        for ( int i = 0; i < na; i++ )
        {
            maxE = std::max( maxE, arr[ i ].e[ 1 ] );
            if ( arr[ i ].dry && arr[ i ].e[ 1 ] > 0.0f && arr[ i ].length < shortest ) { shortest = arr[ i ].length; first = i; }
        }
        Vec3 sum{ 0.0f, 0.0f, 0.0f };
        float weightSum = 0.0f;
        // Behind a wall that gives the sound off itself, the straight line is no clear first arrival.
        const float byWall = v.wallAmp[ 0 ][ 1 ] * v.wallAmp[ 0 ][ 1 ] + v.wallAmp[ 1 ][ 1 ] * v.wallAmp[ 1 ][ 1 ];
        const float early = 1.0f + 3.0f * ( 1.0f - ( 1.0f - occl ) * byWall / std::max( 1e-20f, byWall + arr[ 0 ].e[ 1 ] ) );
        for ( int i = 0; i < na; i++ )
        {
            const float w = arr[ i ].weight * ( i == first && arr[ i ].e[ 1 ] >= maxE * 0.031623f ? ( i == 0 ? early : 4.0f ) : 1.0f );
            sum = sum + arr[ i ].dir * ( w * arr[ i ].e[ 1 ] * arr[ i ].focus );
            weightSum += w * arr[ i ].e[ 1 ];
        }
        const float sumLen = std::sqrt( Dot( sum, sum ) );
        const float focus = weightSum > 1e-30f ? std::clamp( sumLen / weightSum, 0.0f, 1.0f ) : 1.0f;
        // Smoothed in world space: turn toward the target at most 360 deg/s with tau 120 ms; hold
        // the last direction while the field is too spread to place (focus < 0.25). Head turns stay
        // instant: the direction is made head-relative every block below.
        if ( sumLen > 1e-30f )
        {
            const Vec3 target = sum * ( 1.0f / sumLen );
            if ( Dot( v.dirWorld, v.dirWorld ) < 0.5f ) v.dirWorld = target;
            else if ( focus >= 0.25f )
            {
                const float full = std::acos( std::clamp( Dot( v.dirWorld, target ), -1.0f, 1.0f ) );
                v.dirWorld = TurnToward( v.dirWorld, target, TurnStep( full, float( block ) / float( m_config.sampleRate ) ) );
            }
        }

        // The dry sound per band: the root of the summed energies. The ways' part eases over 60 ms
        // like the occlusion (they arrive from the worker 40 times a second); the straight and bent
        // parts are already eased.
        {
            const bool firstBlock = v.appliedGain < 0.0f;
            const float ease = firstBlock ? 1.0f : 1.0f - std::exp( -float( block ) / ( float( m_config.sampleRate ) * 0.06f ) );
            for ( int b = 0; b < 3; b++ ) v.wayAmp[ b ] += ( std::sqrt( wayTarget[ b ] ) - v.wayAmp[ b ] ) * ease;
        }
        float amp[ 3 ];
        for ( int b = 0; b < 3; b++ )
        {
            float e = v.wayAmp[ b ] * v.wayAmp[ b ] * farKeeps;
            for ( int i = 0; i < na; i++ )
                if ( arr[ i ].dry && ( i < wayFirst || i >= wayEnd ) ) e += arr[ i ].e[ b ];
            amp[ b ] = std::sqrt( e );
        }
        if ( m_heardNow )
        {
            // Once the sound itself has ended, only its last bounces are left.
            const float dry = v.sourceEnded ? 0.0f : amp[ 1 ] * mediumGain, ringing = v.sourceEnded ? 0.0f : reverbHeard;
            m_heardNow[ v.slot ].gain.store( std::sqrt( dry * dry + ringing * ringing + earlyHeard * earlyHeard ), std::memory_order_relaxed );
            m_heardNow[ v.slot ].generation.store( v.generation, std::memory_order_release );
        }
        // Our three-band tone (gain and two shelves, as the way render had); flat needs no design.
        const float peak = std::max( { amp[ 0 ], amp[ 1 ], amp[ 2 ] } ), low = std::min( { amp[ 0 ], amp[ 1 ], amp[ 2 ] } );
        ThreeBand tone{ amp[ 1 ], 0.0f, 0.0f };
        if ( peak > 1e-7f && low < peak * 0.999f ) tone = DesignThreeBand( amp, m_config.sampleRate );
        // A file's recorded echo in a room that rings (round 11): after the onset its tail fades
        // further, up to tailGateDb over 0.25 s, by how long the source's room rings (not at all
        // outdoors), and the room's reverb, at full send, carries the tail instead.
        float tailGate = 1.0f;
        if ( v.params.tailGateDb > 0.0f && v.data->tailStart >= 0 && hasProp && v.prop.sourceRegion >= 0 && m_roomLevel > 0.0f )
        {
            const float room = std::clamp( ( m_regions[ v.prop.sourceRegion ].reverbTime[ 1 ] - 0.3f ) / 0.5f, 0.0f, 1.0f );
            const float into = std::clamp( float( v.cursor - double( v.data->tailStart ) ) / ( 0.25f * float( m_config.sampleRate ) ), 0.0f, 1.0f );
            tailGate = std::pow( 10.0f, -v.params.tailGateDb * room * into / 20.0f );
        }
        const float gain = tone.gain * v.volume * v.fadeGain * mediumGain * tailGate;
        const float gainStart = v.appliedGain < 0.0f ? gain : v.appliedGain;
        const float gainStep = ( gain - gainStart ) / float( block );
        for ( int i = 0; i < block; i++ ) in[ i ] *= gainStart + gainStep * float( i + 1 );
        if ( v.appliedGain < 0.0f ) { v.wayLowDb = tone.lowDb; v.wayHighDb = tone.highDb; }
        v.appliedGain = gain;
        for ( Shelf& f : v.wayLow ) f.Process( in, block, Shelf::Coefficient( 1000.0f, m_config.sampleRate ), v.wayLowDb, tone.lowDb, false );
        for ( Shelf& f : v.wayHigh ) f.Process( in, block, Shelf::Coefficient( 5000.0f, m_config.sampleRate ), v.wayHighDb, tone.highDb, true );
        v.wayLowDb = tone.lowDb;
        v.wayHighDb = tone.highDb;
        // Air absorption over the primary arrival's length (the straight line, or the held way),
        // the one thing the direct effect still does.
        if ( m_settings.airAbsorption && audible )
        {
            IPLAirAbsorptionModel air{};
            air.type = IPL_AIRABSORPTIONTYPE_DEFAULT;
            const IPLVector3 from = wayFirst < wayEnd && Dot( v.dirWorld, v.dirWorld ) > 0.25f ? ToSteamAudioPoint( m_listener.position + v.dirWorld * primLength ) : srcSA;
            iplAirAbsorptionCalculate( m_context, from, lisSA, &air, direct.airAbsorption );
            direct.flags = IPLDirectEffectFlags( direct.flags | IPL_DIRECTEFFECTFLAGS_APPLYAIRABSORPTION );
        }
        if ( v.primeDirect )
        {
            // The direct effect eases from "no effect" to its parameters over one block. Run
            // it once on silence so a blocked sound doesn't start with a loud 5 ms burst.
            std::fill( v.out.data[ 0 ], v.out.data[ 0 ] + block, 0.0f );
            IPLAudioBuffer silence{ 1, block, v.out.data };
            IPLAudioBuffer scratch{ 1, block, v.out.data + 1 };
            iplDirectEffectApply( v.direct, &direct, &silence, &scratch );
            v.primeDirect = false;
        }
        // (All that goes to the rooms and the echo is taken from the input by now.)
        if ( v.params.directHighDb != 0.0f ) v.toneDirect.Process( v.in.data[ 0 ], block, Shelf::Coefficient( kHighShelfHz, m_config.sampleRate ), v.params.directHighDb, true );
        iplDirectEffectApply( v.direct, &direct, &v.in, &v.directOut );
        if ( !AllFinite( v.directOut.data[ 0 ], block ) )
        {
            // Round 14: the effect's state is spoilt for good (a reset keeps it): the voice ends, and
            // the game thread gives the slot a new effect before its next sound. What it fed this
            // block is caught at the output (RenderBlock), which starts the reverbs clean.
            if ( m_poisoned ) m_poisoned[ v.slot ].store( true, std::memory_order_release );
            ReleaseVoice( v );
            return;
        }

        // Direction.
        const float* mono = v.directOut.data[ 0 ];
        if ( !m_settings.hrtf || ( flags & SOUND_OMNI ) || v.params.level == 0 )
        {
            constexpr float kCentre = 0.70710678f;
            for ( int i = 0; i < block; i++ )
            {
                left[ i ] += mono[ i ] * kCentre;
                right[ i ] += mono[ i ] * kCentre;
            }
        }
        else
        {
            // Heard from the one blended direction (world space, eased above), made head-relative
            // here every block, so turning your head is instant.
            IPLVector3 direction{ 0.0f, 0.0f, -1.0f };
            if ( distUnits > 0.5f && Dot( v.dirWorld, v.dirWorld ) > 0.25f )
            {
                direction = iplCalculateRelativeDirection( m_context, ToSteamAudioPoint( m_listener.position + v.dirWorld * 100.0f ), lisSA,
                    ToSteamAudioDirection( m_listener.forward ), ToSteamAudioDirection( m_listener.up ) );
            }
            if ( m_directions )
            {
                DirectionProbe& probe = m_directions[ v.slot ];
                probe.x.store( direction.x, std::memory_order_relaxed );
                probe.y.store( direction.y, std::memory_order_relaxed );
                probe.z.store( direction.z, std::memory_order_relaxed );
                probe.lx.store( m_listener.position.x, std::memory_order_relaxed );
                probe.ly.store( m_listener.position.y, std::memory_order_relaxed );
                probe.lz.store( m_listener.position.z, std::memory_order_relaxed );
                if ( probe.generation.load( std::memory_order_relaxed ) != v.generation )
                {
                    probe.energyLeft.store( 0.0, std::memory_order_relaxed );
                    probe.energyRight.store( 0.0, std::memory_order_relaxed );
                    probe.pathLeft.store( 0.0, std::memory_order_relaxed );
                    probe.pathRight.store( 0.0, std::memory_order_relaxed );
                }
                probe.occlusion.store( v.pathApplied.occlusion, std::memory_order_relaxed );
                probe.pathing.store( pathing, std::memory_order_relaxed );
                probe.generation.store( v.generation, std::memory_order_release );
            }
            IPLBinauralEffectParams binaural{};
            binaural.direction = direction;
            binaural.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
            // Width from focus: one direction is fully placed; a split field (two doorways either
            // side) stays wide and centred instead of snapping to one of them. Under water,
            // direction is hard to tell (sound reaches both ears through the skull).
            binaural.spatialBlend = ( 0.35f + 0.65f * focus ) * ( m_listenerInWater ? 0.35f : 1.0f );
            binaural.hrtf = m_hrtf;
            binaural.peakDelays = nullptr;
            iplBinauralEffectApply( v.binaural, &binaural, &v.directOut, &v.out );

            // Direction emphasis (settings): the far ear quieter for a sound to the side, brighter
            // above, duller below. direction is in listener space: x right, y up.
            float ear[ 2 ] = { 1.0f, 1.0f };
            if ( m_settings.widthBoost > 0.0f )
            {
                const float side = std::clamp( direction.x, -1.0f, 1.0f );
                ear[ side > 0.0f ? 0 : 1 ] = std::pow( 10.0f, -9.0f * std::min( 1.0f, m_settings.widthBoost ) * std::fabs( side ) / 20.0f );
            }
            if ( m_settings.heightBoost > 0.0f )
            {
                const float tiltDb = 6.0f * std::min( 1.0f, m_settings.heightBoost ) * std::clamp( direction.y, -1.0f, 1.0f );
                const float c = Shelf::Coefficient( kHighShelfHz, m_config.sampleRate );
                for ( int e = 0; e < 2; e++ ) v.tilt[ e ].Process( v.out.data[ e ], block, c, tiltDb, true );
            }
            float* outs[ 2 ] = { left, right };
            double energy[ 2 ] = { 0.0, 0.0 };
            for ( int e = 0; e < 2; e++ )
            {
                const float start = v.appliedEar[ e ] < 0.0f ? ear[ e ] : v.appliedEar[ e ];
                const float earStep = ( ear[ e ] - start ) / float( block );
                const float* o = v.out.data[ e ];
                for ( int i = 0; i < block; i++ )
                {
                    const float x = o[ i ] * ( start + earStep * float( i + 1 ) );
                    outs[ e ][ i ] += x;
                    energy[ e ] += double( x ) * x;
                }
                v.appliedEar[ e ] = ear[ e ];
            }
            if ( m_directions )
            {
                DirectionProbe& probe = m_directions[ v.slot ];
                probe.energyLeft.store( probe.energyLeft.load( std::memory_order_relaxed ) + energy[ 0 ], std::memory_order_relaxed );
                probe.energyRight.store( probe.energyRight.load( std::memory_order_relaxed ) + energy[ 1 ], std::memory_order_relaxed );
            }
        }

        if ( renderPath )
        {
            IPLPathEffectParams pp{};
            for ( int k = 0; k < 3; k++ ) pp.eqCoeffs[ k ] = pathing ? std::clamp( pathResult.eq[ k ], 0.0f, 1.0f ) : 1.0f;
            pp.shCoeffs = v.pathSh;
            pp.order = 1;
            pp.binaural = IPL_TRUE;
            pp.hrtf = m_hrtf;
            IPLCoordinateSpace3 l{};
            l.origin = lisSA;
            l.ahead = ToSteamAudioDirection( m_listener.forward );
            l.up = ToSteamAudioDirection( m_listener.up );
            l.right = { l.ahead.y * l.up.z - l.ahead.z * l.up.y, l.ahead.z * l.up.x - l.ahead.x * l.up.z, l.ahead.x * l.up.y - l.ahead.y * l.up.x };
            pp.listener = l;
            pp.normalizeEQ = IPL_FALSE;
            iplPathEffectApply( v.path, &pp, &v.pathIn, &v.pathOut );
            double energy[ 2 ] = { 0.0, 0.0 };
            for ( int i = 0; i < block; i++ )
            {
                left[ i ] += v.pathOut.data[ 0 ][ i ];
                right[ i ] += v.pathOut.data[ 1 ][ i ];
                energy[ 0 ] += double( v.pathOut.data[ 0 ][ i ] ) * v.pathOut.data[ 0 ][ i ];
                energy[ 1 ] += double( v.pathOut.data[ 1 ][ i ] ) * v.pathOut.data[ 1 ][ i ];
            }
            if ( m_directions && m_directions[ v.slot ].generation.load( std::memory_order_relaxed ) == v.generation )
            {
                DirectionProbe& probe = m_directions[ v.slot ];
                probe.pathLeft.store( probe.pathLeft.load( std::memory_order_relaxed ) + energy[ 0 ], std::memory_order_relaxed );
                probe.pathRight.store( probe.pathRight.load( std::memory_order_relaxed ) + energy[ 1 ], std::memory_order_relaxed );
            }
            v.appliedPathGain = pathGain;
        }

        // End of life. A fade that reached 0 keeps the voice a few blocks on silence, so the binaural
        // and path effects ring out their last samples instead of being cut, then releases it.
        if ( v.fadeFlush > 0 )
        {
            if ( --v.fadeFlush <= 0 ) ReleaseVoice( v );
            return;
        }
        // One that ended by itself stays until its last bounce off the walls has been heard.
        if ( v.sourceEnded )
        {
            v.earlyTail++;
            if ( --v.tailBlocks <= 0 && ( !v.earlyUsed || v.earlyTail > v.early.TailBlocks() ) ) ReleaseVoice( v );
        }
    }

    // amp: how loud it would be fed. A room's reverb that is under half as loud gives way (beta14: the
    // first six kept theirs as long as anything at all fed them, however faint, and your own room or
    // a shot next door went without).
    Engine::RoomBus* Engine::RoomBusFor( int region, float amp )
    {
        if ( !m_roomBuses || !m_regions || region < 0 || region >= m_regionCount ) return nullptr;
        region = m_regions[ region ].bus;
        for ( int k = 0; k < kRoomBuses; k++ )
            if ( m_roomBuses[ size_t( k ) ].region == region ) return &m_roomBuses[ size_t( k ) ];
        // A free one; else a silent one, else the quietest; your own room's never.
        RoomBus* pick = nullptr;
        for ( int k = 0; k < kRoomBuses && !pick; k++ )
            if ( m_roomBuses[ size_t( k ) ].region < 0 ) pick = &m_roomBuses[ size_t( k ) ];
        if ( !pick )
        {
            float quietest = region == m_blockRegion ? 1e30f : 0.5f * amp * amp;
            for ( int k = 0; k < kRoomBuses; k++ )
            {
                RoomBus& b = m_roomBuses[ size_t( k ) ];
                if ( b.region == m_blockRegion ) continue;
                const float level = !b.fed && b.reverb.Silent() ? -1.0f : std::max( b.loud, b.asked );
                if ( level < quietest )
                {
                    quietest = level;
                    pick = &b;
                }
            }
        }
        if ( !pick ) return nullptr;
        if ( pick->region >= 0 && !pick->reverb.Silent() )
        {
            // Taken while still ringing (round 11): its tail moves to a retiring bus and fades out
            // over kRetireSeconds instead of being cut. The swap only exchanges buffers (no
            // allocation); the retiring bus's old, silent reverb is set up for the new room below.
            m_reverbsTaken.fetch_add( 1, std::memory_order_relaxed );
            RoomBus* ret = nullptr;
            for ( int k = kRoomBuses; k < kRoomBuses + kRetireBuses; k++ )
            {
                RoomBus& b = m_roomBuses[ size_t( k ) ];
                if ( !b.retiring ) { ret = &b; break; }
                if ( !ret || b.retireGain < ret->retireGain ) ret = &b;   // all busy: the most faded gives way
            }
            if ( ret )
            {
                std::swap( ret->reverb, pick->reverb );
                ret->ears = pick->ears;
                ret->region = pick->region;
                ret->from = pick->from;
                ret->area = pick->area;
                ret->hasFrom = pick->hasFrom;
                ret->own = pick->own;
                ret->appliedGain = pick->appliedGain;
                ret->retiring = true;
                ret->retireGain = 1.0f;
                if ( ret->binaural ) iplBinauralEffectReset( ret->binaural );
            }
        }
        const RegionAcoustic& r = m_regions[ region ];
        const float rings[ 3 ] = { r.reverbTime[ 0 ] * r.ring, r.reverbTime[ 1 ] * r.ring, r.reverbTime[ 2 ] * r.ring };
        pick->reverb.Configure( rings, r.meanFreePath, uint32_t( region ) );
        pick->ears.Reset();
        pick->region = region;
        pick->idle = 0;
        pick->fed = false;
        // As loud as it was given for, not from nothing: the room that lost it would take it back in
        // the next block, and so on for as long as both sound.
        pick->asked = 0.0f;
        pick->loud = amp * amp;
        pick->own = -1.0f;
        pick->appliedGain = -1.0f;
        pick->hasFrom = false;
        pick->fromWeight = 0.0f;
        pick->fromAcc = pick->fromAvg = Vec3{};
        pick->fromAccWeight = pick->fromAvgWeight = 0.0f;
        std::fill( pick->send.begin(), pick->send.end(), 0.0f );
        if ( pick->binaural ) iplBinauralEffectReset( pick->binaural );
        return pick;
    }

    void Engine::RenderRoomBuses( float* left, float* right )
    {
        const int block = m_config.frameSize;
        const IPLVector3 lisSA = ToSteamAudioPoint( m_listener.position );
        int ringing = 0;
        // The reverb setting's loudness, ramped over the block.
        const float levelStart = m_roomLevelApplied < 0.0f ? m_roomLevel : m_roomLevelApplied;
        const float levelStep = ( m_roomLevel - levelStart ) / float( block );
        m_roomLevelApplied = m_roomLevel;
        const float retireStep = float( block ) / ( kRetireSeconds * float( m_config.sampleRate ) );
        for ( int k = 0; k < kRoomBuses + kRetireBuses; k++ )
        {
            RoomBus& b = m_roomBuses[ size_t( k ) ];
            const bool retire = k >= kRoomBuses;
            float fadeStart = 1.0f, fadeEnd = 1.0f;
            if ( retire )
            {
                // A tail that gave its bus away: no input, fading out, then free.
                if ( !b.retiring ) continue;
                fadeStart = b.retireGain;
                fadeEnd = b.retireGain = std::max( 0.0f, b.retireGain - retireStep );
                if ( fadeStart <= 0.0f || b.reverb.Silent() )
                {
                    b.retiring = false;
                    b.region = -1;
                    continue;
                }
                std::fill( b.send.begin(), b.send.end(), 0.0f );
                b.fed = false;
            }
            else
            {
                if ( b.region < 0 ) continue;
                b.idle = b.fed ? 0 : b.idle + 1;
                b.loud += ( b.asked - b.loud ) * ( 1.0f - std::exp( -float( block ) / ( 0.2f * float( m_config.sampleRate ) ) ) );
                if ( !b.fed && b.reverb.Silent() )
                {
                    // Nothing in it, nothing ringing: the next sound finds it where it is then, not where
                    // it was heard from last (review 5: into a room without a sound, and your first shot
                    // there still came from its doorway, 16 dB too weak).
                    b.own = b.appliedGain = -1.0f;
                    b.hasFrom = false;
                    b.fromAvg = Vec3{};
                    b.fromAvgWeight = b.fromWeight = 0.0f;
                    b.ears.Reset();
                    continue;
                }
            }
            ringing++;
            // Where it is heard from (round 11, directions): the energy-weighted opening of what fed
            // it, remembered over ~200 ms (eased below, where it is used).
            const bool fedFrom = b.fromAccWeight > 0.0f;
            if ( fedFrom )
            {
                const float keep = std::exp( -float( block ) / ( 0.2f * float( m_config.sampleRate ) ) );
                b.fromAvg = b.fromAvg * keep + b.fromAcc;
                b.fromAvgWeight = b.fromAvgWeight * keep + b.fromAccWeight;
            }
            b.fromAcc = Vec3{};
            b.fromAccWeight = 0.0f;
            std::fill( b.wetL.begin(), b.wetL.end(), 0.0f );
            std::fill( b.wetR.begin(), b.wetR.end(), 0.0f );
            b.reverb.Process( b.send.data(), b.wetL.data(), b.wetR.data(), block );
            for ( int i = 0; i < block; i++ )
            {
                const float t = float( i + 1 ) / float( block );
                const float g = ( levelStart + levelStep * float( i + 1 ) ) * ( fadeStart + ( fadeEnd - fadeStart ) * t );
                b.wetL[ size_t( i ) ] *= g;
                b.wetR[ size_t( i ) ] *= g;
            }

            // Your own room all round you; another room from its opening, eased over
            // kLeaveRoomSeconds as you walk from one into the other (round 11: 0.1 s). A retiring
            // tail keeps where it was heard from.
            const float ownTarget = retire ? ( b.own < 0.0f ? ( b.hasFrom ? 0.0f : 1.0f ) : b.own ) : ( ( b.region == m_blockRegion || !b.hasFrom ) ? 1.0f : 0.0f );
            const float ownStart = b.own < 0.0f ? ownTarget : b.own;
            const float ownEnd = ownStart + ( ownTarget - ownStart ) * std::min( 1.0f, float( block ) / ( kLeaveRoomSeconds * float( m_config.sampleRate ) ) );
            const float ownStep = ( ownEnd - ownStart ) / float( block );
            b.own = ownEnd;
            if ( ownStart > 1e-4f || ownEnd > 1e-4f )
            {
                const float ears = EarsAlike::Coefficient( m_config.sampleRate );
                for ( int i = 0; i < block; i++ )
                {
                    const float g = ownStart + ownStep * float( i + 1 );
                    float l = b.wetL[ size_t( i ) ], r = b.wetR[ size_t( i ) ];
                    b.ears.Process( l, r, ears );
                    left[ i ] += l * g;
                    right[ i ] += r * g;
                }
            }
            if ( !b.hasFrom || ( ownStart > 0.9999f && ownEnd > 0.9999f ) ) continue;

            // Through the opening: the room's reverberant field leaves by the opening's area and
            // spreads out (on its axis a share S / (4 pi d^2) of the energy density in the room;
            // half of it standing in the opening).
            if ( fedFrom && b.fromAvgWeight > 1e-30f )
            {
                // Eased like a voice's direction: seen from you, it turns at most 360 deg/s (tau
                // 120 ms); its distance eases with the same tau.
                const Vec3 target = b.fromAvg * ( 1.0f / b.fromAvgWeight ) - m_listener.position;
                const Vec3 now = b.from - m_listener.position;
                const float dNow = std::sqrt( Dot( now, now ) ), dTarget = std::sqrt( Dot( target, target ) );
                if ( dTarget > 1e-3f )
                {
                    const float dt = float( block ) / float( m_config.sampleRate );
                    const Vec3 t = target * ( 1.0f / dTarget );
                    Vec3 dir = t;
                    if ( dNow > 1.0f )
                    {
                        const Vec3 u = now * ( 1.0f / dNow );
                        dir = TurnToward( u, t, TurnStep( std::acos( std::clamp( Dot( u, t ), -1.0f, 1.0f ) ), dt ) );
                    }
                    b.from = m_listener.position + dir * ( dNow + ( dTarget - dNow ) * ( 1.0f - std::exp( -dt / 0.12f ) ) );
                }
            }
            const Vec3 to = b.from - m_listener.position;
            const float dist = UnitsToMetres( std::sqrt( Dot( to, to ) ) );
            const float area = std::max( 0.05f, b.area );
            const float d2 = std::max( dist * dist, area / 6.2831853f );
            const float gain = std::sqrt( area / ( 12.566371f * d2 ) );
            const float gainStart = b.appliedGain < 0.0f ? gain : b.appliedGain;
            const float gainStep = ( gain - gainStart ) / float( block );
            b.appliedGain = gain;
            for ( int i = 0; i < block; i++ )
            {
                const float away = 1.0f - ( ownStart + ownStep * float( i + 1 ) );
                b.mono.data[ 0 ][ i ] = 0.70710678f * ( b.wetL[ size_t( i ) ] + b.wetR[ size_t( i ) ] ) * away * ( gainStart + gainStep * float( i + 1 ) );
            }
            if ( !m_settings.hrtf || dist < 0.05f )
            {
                for ( int i = 0; i < block; i++ )
                {
                    const float x = b.mono.data[ 0 ][ i ] * 0.70710678f;
                    left[ i ] += x;
                    right[ i ] += x;
                }
                continue;
            }
            IPLBinauralEffectParams bp{};
            bp.direction = iplCalculateRelativeDirection( m_context, ToSteamAudioPoint( b.from ), lisSA,
                ToSteamAudioDirection( m_listener.forward ), ToSteamAudioDirection( m_listener.up ) );
            bp.interpolation = IPL_HRTFINTERPOLATION_BILINEAR;
            // Close to a wide opening it comes from a wide angle, not a point.
            bp.spatialBlend = std::clamp( dist / ( std::sqrt( area ) + 0.5f ), 0.3f, 1.0f ) * ( m_listenerInWater ? 0.35f : 1.0f );
            bp.hrtf = m_hrtf;
            bp.peakDelays = nullptr;
            iplBinauralEffectApply( b.binaural, &bp, &b.mono, &b.out );
            for ( int i = 0; i < block; i++ )
            {
                left[ i ] += b.out.data[ 0 ][ i ];
                right[ i ] += b.out.data[ 1 ][ i ];
            }
        }
        m_roomBusesShared.store( ringing, std::memory_order_relaxed );
    }
}
