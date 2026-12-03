module LiveDeviceValidation

    using AudioPlugins
    using TOML

    const SAMPLE_RATE = 48_000
    const BLOCK_SIZE = 256

    function observe(session, signal, output, capture, duration)
        start = time_ns()
        tagged_blocks = 0
        peak = 0.0f0
        while (time_ns() - start) / 1.0e9 < duration + 3
            poll!(session) || error("the live session stopped during the signal check")
            capture || try_write!(session, signal)
            metadata = try_read!(session, output)
            if metadata !== nothing
                all(isfinite, output) || error("the live session returned a nonfinite sample")
                if metadata.input_sequence !== nothing
                    peak = max(peak, maximum(abs, output))
                    tagged_blocks += 1
                end
            end
            elapsed = (time_ns() - start) / 1.0e9
            if elapsed >= duration && tagged_blocks >= 8 && peak > 0
                return (; tagged_blocks, peak)
            end
            sleep(0.002)
        end
        signal_kind = capture ? "capture signal" : "playback tone"
        error("expected eight tagged blocks and a nonzero $signal_kind, got $tagged_blocks blocks and peak $peak")
    end

    function observe_disconnect(session)
        println(stderr, "Unplug the selected audio device now. Waiting up to 30 seconds for device loss.")
        start = time_ns()
        while time_ns() - start < 30_000_000_000
            if !poll!(session)
                device_stats(session).lost != 0 || error("the live session stopped without reporting device loss")
                return nothing
            end
            sleep(0.01)
        end
        error("the live session did not report device loss within 30 seconds")
    end

    function probe_device(
            path, plugin_id; format = :clap, backend, channels, playback_device,
            capture_device = nothing, disconnect = false, duration = 2.0, library = nothing
        )
        channels in (1, 2) || throw(ArgumentError("channels must be 1 or 2"))
        isfinite(duration) && duration > 0 || throw(ArgumentError("duration must be positive and finite"))
        playback_device >= 0 || throw(ArgumentError("select a playback index from the current device list"))
        capture = capture_device !== nothing
        !capture || capture_device >= 0 || throw(ArgumentError("select a capture index from the current device list"))
        backend == :null && (capture || disconnect) && throw(ArgumentError("capture and disconnect checks require a native device backend"))

        signal = repeat([0.025f0 * sinpi(6.0f0 * i / BLOCK_SIZE) for i in 0:(BLOCK_SIZE - 1)]; inner = channels)
        output = similar(signal)
        library_option = library === nothing ? (;) : (; library)
        return open_live(
            path; plugin_id, format, backend, channels, playback_device, capture,
            capture_device = something(capture_device, -1), driver = :device,
            sample_rate = SAMPLE_RATE, block_size = BLOCK_SIZE, library_option...
        ) do session
            capture || try_write!(session, signal)
            start!(session)
            observation = observe(session, signal, output, capture, duration)
            live = live_stats(session)
            live.error == 0 || error("the native worker reported error $(live.error)")
            device = device_stats(session)
            device.lost == 0 || error("the device was lost before the signal check finished")
            disconnect && observe_disconnect(session)
            return Dict(
                "format" => string(format), "requested_backend" => string(backend),
                "null_backend" => backend == :null, "mode" => capture ? "duplex" : "playback",
                "disconnect_reported" => disconnect,
                "playback_index" => playback_device, "capture_index" => something(capture_device, -1),
                "os" => string(Sys.KERNEL), "architecture" => string(Sys.ARCH),
                "julia" => string(VERSION), "audioplugins" => string(pkgversion(AudioPlugins)),
                "tagged_blocks" => observation.tagged_blocks, "output_peak" => observation.peak,
                "session_rate" => SAMPLE_RATE, "channels" => channels, "native_backend_code" => device.backend,
                "device_rate" => device.device_sample_rate, "device_period_frames" => device.device_period_frames,
                "buffering_frames" => device.buffering_frames, "device_underruns" => device.underruns,
                "device_overruns" => device.overruns, "deadline_misses" => live.deadline_misses,
            )
        end
    end

    const USAGE = """
    julia --project=. contrib/live-device-validation/probe.jl list BACKEND
    julia --project=. contrib/live-device-validation/probe.jl play FORMAT BACKEND PATH ID CHANNELS PLAYBACK
    julia --project=. contrib/live-device-validation/probe.jl duplex FORMAT BACKEND PATH ID CHANNELS PLAYBACK CAPTURE
    julia --project=. contrib/live-device-validation/probe.jl unplug FORMAT BACKEND PATH ID CHANNELS PLAYBACK [CAPTURE]
    """

    function main(args)
        if args == ["--help"]
            print(USAGE)
            return nothing
        end
        if length(args) == 2 && first(args) == "list"
            backend = Symbol(args[2])
            for capture in (false, true)
                println(capture ? "Capture" : "Playback")
                for device in audio_devices(; backend, capture)
                    println(device.index, "\t", device.name)
                end
            end
            return nothing
        end
        length(args) in (7, 8) || throw(ArgumentError(USAGE))
        mode, format, backend, path, plugin_id, channels, playback = args[1:7]
        capture = length(args) == 8 ? parse(Int, args[8]) : nothing
        valid_mode = (mode == "play" && capture === nothing) || (mode == "duplex" && capture !== nothing) || mode == "unplug"
        valid_mode || throw(ArgumentError(USAGE))
        report = probe_device(
            path, plugin_id; format = Symbol(format), backend = Symbol(backend), channels = parse(Int, channels),
            playback_device = parse(Int, playback), capture_device = capture, disconnect = mode == "unplug"
        )
        TOML.print(stdout, report; sorted = true)
        return nothing
    end

end

if abspath(PROGRAM_FILE) == @__FILE__
    LiveDeviceValidation.main(ARGS)
end
