using AudioPlugins, Test
using Scratch: get_scratch!

const AP = AudioPlugins
const INPUT = [0.5, -0.25, 1.0, -0.5, -0.125, 0.75, 0.25, -1.0]
const FIXTURE_MODE = "AP_CLAP_TEST_FAULT"

include("isolation_resources.jl")

process_state(pid) = strip(read(ignorestatus(`/bin/ps -o state= -p $pid`), String))
function retired(pid)
    state = process_state(pid)
    return isempty(state) || startswith(state, "Z")
end
signal_process(pid, signal) = success(run(ignorestatus(`/bin/kill -$signal $pid`)))


function expect_failure(f, operation, reason; exit_code = nothing, signal = nothing)
    result = try
        f()
        nothing
    catch err
        err
    end
    @test result isa IsolatedClapError
    if result isa IsolatedClapError
        @test (result.operation, result.reason, result.exit_code, result.signal) ==
            (operation, reason, exit_code, signal)
        return result.detail
    end
    return ""
end

function gain_block(bundle)
    return IsolatedClapInstance(bundle; plugin_id = "ap.gain", block_size = 4, channels = 2) do host
        @test clap_is_open(host)
        @test clap_process!(host, INPUT; params = (0 => 0.5,)) == INPUT .* 0.5
        @test clap_process!(host, INPUT; params = (0.0 => 0.25,)) == INPUT .* 0.25
        nothing
    end
end

@testset "CLAP isolation API" begin
    bundle = clap_test_bundle()
    expected = clap_scan(bundle)

    @testset "default path and lazy build" begin
        @test clap_host_available()
        @test AP._ISOLATION_BUILD[] === nothing
        mktempdir() do dir
            withenv("PATH" => dir) do
                clap_open!(bundle; plugin_id = "ap.gain", block_size = 8)
                try
                    token = clap_fill!(INPUT)
                    output = AP.clp_process(token, 0, 0.5, -1, 0, -1, 0, -1, 0)
                    @test clap_out(output) == INPUT .* 0.5
                finally
                    clap_close!()
                end
                @test_throws ArgumentError IsolatedClapInstance(bundle; sample_rate = Inf)
                @test_throws ErrorException clap_scan_isolated(bundle)
            end
            cc = joinpath(dir, "cc")
            write(cc, "#!/bin/sh\necho isolated compiler failure >&2\nexit 73\n")
            chmod(cc, 0o700)
            cache = get_scratch!(AP, "clap_isolation")
            before = readdir(cache)
            withenv("PATH" => dir) do
                err = try
                    clap_scan_isolated(bundle)
                    nothing
                catch caught
                    caught
                end
                @test err isa ErrorException
                @test occursin("exit 73", sprint(showerror, err))
                @test occursin("isolated compiler failure", sprint(showerror, err))
            end
            @test readdir(cache) == before
        end
        @test AP._ISOLATION_BUILD[] === nothing

        clap_open!(bundle; plugin_id = "ap.gain", block_size = 8)
        try
            @test clap_scan_isolated(bundle) == expected
            @test clap_is_open()
            gain_block(bundle)
            output = AP.clp_process(clap_fill!(INPUT), 0, 0.25, -1, 0, -1, 0, -1, 0)
            @test clap_out(output) == INPUT .* 0.25
        finally
            clap_close!()
        end
    end

    @testset "symlink followed by parent traversal" begin
        mktempdir() do dir
            parent = mkpath(joinpath(dir, "target"))
            nested = mkpath(joinpath(parent, "nested"))
            symlink(nested, joinpath(dir, "link"))
            cp(bundle, joinpath(parent, "effect.clap"))

            relative = joinpath("link", "..", "effect.clap")
            cd(dir) do
                for path in (relative, joinpath(dir, relative))
                    @test clap_scan_isolated(path) == expected
                    @test IsolatedClapInstance(path; block_size = length(INPUT)) do host
                        clap_process!(host, INPUT; params = (0 => 0.5,)) == INPUT .* 0.5
                    end
                end
            end
        end
    end

    @testset "parameter iteration can query the host from another task" begin
        IsolatedClapInstance(bundle; block_size = length(INPUT)) do host
            @sync begin
                params = (
                    begin
                            observer = @async clap_is_open(host)
                            timedwait(() -> istaskdone(observer), 5) == :ok ||
                            error("clap_is_open did not finish during parameter iteration")
                            @test fetch(observer)
                            0 => gain
                        end for gain in (0.5,)
                )
                @test clap_process!(host, INPUT; params) == INPUT .* 0.5
            end
        end
    end

    mktempdir() do dir
        src = joinpath(@__DIR__, "..", "contrib", "clap-isolation", "fault_fixture.c")
        fixture = joinpath(dir, "fault.clap")
        run(`$(AP._c_compiler()) -std=gnu11 -O2 -fPIC -shared -Wall -Wextra -Werror -o $fixture $src`)

        @testset "scan and open descriptor validation" begin
            for (mode, expected_detail) in (
                    ("large-count", "4096"), ("large-name", "255 bytes"),
                    ("invalid-name", "UTF-8"), ("duplicate-id", "duplicate"),
                )
                withenv(FIXTURE_MODE => mode, "AP_CLAP_TEST_REFUSE_CREATE" => "1") do
                    @test occursin(
                        expected_detail, expect_failure(:scan, :host_error) do
                            clap_scan_isolated(fixture)
                        end
                    )
                    for id in ("", mode == "duplicate-id" ? "ap.onepole" : "ap.gain")
                        @test occursin(
                            expected_detail, expect_failure(:open, :host_error) do
                                IsolatedClapInstance(fixture; plugin_id = id)
                            end
                        )
                    end
                end
            end
            withenv(FIXTURE_MODE => "max-name") do
                @test first(clap_scan_isolated(fixture)).name == repeat("x", 255)
            end
            @test clap_scan_isolated(fixture) == expected
            @test occursin(
                "dlopen", expect_failure(:scan, :host_error) do
                    clap_scan_isolated(joinpath(dir, "missing.clap"))
                end
            )
        end

        @testset "inherited descriptors" begin
            open(src) do file
                parent_fd = ccall(:fcntl, Cint, (Cint, Cint, Cint...), fd(file), 0, 64)
                @test parent_fd >= 64
                try
                    withenv("AP_CLAP_TEST_PARENT_FD" => string(parent_fd)) do
                        @test clap_scan_isolated(fixture) == expected
                    end
                finally
                    ccall(:close, Cint, (Cint,), parent_fd)
                end
            end
        end

        @testset "argument validation and serialized blocks" begin
            @test_throws ArgumentError clap_scan_isolated(fixture; timeout = 0)
            @test_throws ArgumentError clap_scan_isolated(fixture; timeout = Inf)
            @test_throws ArgumentError clap_scan_isolated(fixture; timeout = 1.0e12)
            @test_throws ArgumentError IsolatedClapInstance(fixture; block_size = 8193)
            @test_throws ArgumentError IsolatedClapInstance(fixture; channels = 0)
            @test_throws ArgumentError IsolatedClapInstance(fixture; sample_rate = NaN)
            @test_throws ArgumentError IsolatedClapInstance(fixture; plugin_id = repeat("x", 256))
            instance = IsolatedClapInstance(fixture; block_size = 8)
            try
                @test_throws ArgumentError clap_process!(instance, INPUT[1:7])
                @test_throws ArgumentError clap_process!(instance, fill(NaN, 8))
                @test_throws ArgumentError clap_process!(instance, fill(Float64(floatmax(Float32)) * 2, 8))
                for parameters in (
                        (-1 => 0.5,), (0.5 => 0.5,), (1 => 0.5,),
                        (typemax(UInt32) => 0.5,), (0 => Inf,), (0 => 1, 0 => 2),
                    )
                    @test_throws ArgumentError clap_process!(instance, INPUT; params = parameters)
                end
                @test clap_is_open(instance)
                first_block = Threads.@spawn clap_process!(instance, INPUT; params = (0 => 0.5,))
                second_block = Threads.@spawn clap_process!(instance, INPUT; params = (0 => 0.25,))
                @test fetch(first_block) == INPUT .* 0.5
                @test fetch(second_block) == INPUT .* 0.25
            finally
                clap_close!(instance)
            end
            @test clap_close!(instance) === nothing
            @test !clap_is_open(instance)
            @test_throws ArgumentError clap_process!(instance, INPUT)

            IsolatedClapInstance(bundle; plugin_id = "ap.onepole", block_size = 2) do host
                @test clap_process!(host, [1, 0]; params = (0 => 0.5,)) == [0.5, 0.25]
                @test clap_process!(host, [0, 0]) == [0.125, 0.0625]
            end
        end

        @testset "narrow integer dimensions" begin
            samples = repeat([0.5, -1.0], 255)
            IsolatedClapInstance(bundle; block_size = UInt8(255), channels = UInt8(2)) do host
                @test clap_process!(host, samples; params = (0 => 0.5,)) == samples .* 0.5
            end
        end

        @testset "failure, cleanup and recovery" begin
            before = resources()
            if Sys.isapple()
                IsolatedClapInstance(fixture) do host
                    @test clap_is_open(host)
                    @test length(resources().children) == length(before.children) + 1
                end
                @test resources() == before
                withenv(FIXTURE_MODE => "descendant") do
                    IsolatedClapInstance(fixture; block_size = length(INPUT), timeout = 1) do host
                        expect_failure(:process, :worker_exit; exit_code = 86) do
                            clap_process!(host, INPUT)
                        end
                        @test !clap_is_open(host)
                    end
                end
                @test resources() == before
                for signal in ("STOP", "KILL")
                    withenv(FIXTURE_MODE => "hang") do
                        IsolatedClapInstance(fixture; block_size = length(INPUT), timeout = 0.5) do host
                            monitor = only(setdiff(macos_children(getpid()), before.children))
                            worker = only(macos_children(monitor))
                            @test signal_process(monitor, signal)
                            try
                                if signal == "STOP"
                                    @test timedwait(() -> startswith(process_state(monitor), "T"), 5) == :ok
                                end
                                elapsed = @elapsed detail = expect_failure(:process, :ipc_error) do
                                    clap_process!(host, INPUT)
                                end
                                @test !isempty(detail)
                                @test elapsed < 5
                                @test !clap_is_open(host)
                                @test timedwait(() -> retired(worker), 5) == :ok
                                if signal == "STOP" && (
                                        startswith(detail, "retire worker monitor without an audit token") ||
                                            startswith(detail, "signal worker monitor by audit token")
                                    )
                                    @test startswith(process_state(monitor), "T")
                                    @test signal_process(monitor, "CONT")
                                end
                                @test timedwait(() -> !(monitor in macos_children(getpid())), 5) == :ok
                            finally
                                if signal == "STOP" && monitor in macos_children(getpid())
                                    signal_process(monitor, "KILL")
                                end
                            end
                        end
                    end
                    @test timedwait(() -> resources() == before, 5) == :ok
                end
            end
            withenv(FIXTURE_MODE => "discovery") do
                expect_failure(:scan, :worker_exit; exit_code = 86) do
                    clap_scan_isolated(fixture)
                end
            end
            @test resources() == before
            gain_block(bundle)
            withenv(FIXTURE_MODE => "initialization") do
                expect_failure(:open, :worker_exit; exit_code = 86) do
                    IsolatedClapInstance(fixture)
                end
            end
            @test resources() == before
            gain_block(bundle)
            @test occursin(
                "no plugin with id", expect_failure(:open, :host_error) do
                    IsolatedClapInstance(bundle; plugin_id = "ap.missing")
                end
            )
            @test resources() == before

            for (mode, reason, code, signal) in (
                    ("processing", :worker_exit, 86, nothing),
                    ("hang", :timeout, nothing, 9),
                    ("process-error", :host_error, nothing, nothing),
                )
                withenv(FIXTURE_MODE => mode) do
                    IsolatedClapInstance(fixture; block_size = 8, timeout = 0.3) do host
                        elapsed = @elapsed detail = expect_failure(:process, reason; exit_code = code, signal) do
                            clap_process!(host, INPUT; params = (0 => 0.5,))
                        end
                        mode == "hang" && @test 0.25 <= elapsed < 5
                        reason == :host_error && @test occursin("CLAP_PROCESS_ERROR", detail)
                        @test !clap_is_open(host)
                        @test clap_close!(host) === nothing
                    end
                end
                @test resources() == before
                gain_block(bundle)
            end

            withenv(FIXTURE_MODE => "teardown") do
                expect_failure(:close, :worker_exit; exit_code = 86) do
                    IsolatedClapInstance(fixture; block_size = 8) do host
                        @test clap_process!(host, INPUT) == INPUT
                    end
                end
            end
            @test resources() == before
            gain_block(bundle)

            saved = Ref{IsolatedClapInstance}()
            @test_throws ErrorException("body failed") IsolatedClapInstance(bundle) do host
                saved[] = host
                error("body failed")
            end
            @test !clap_is_open(saved[])
            @test resources() == before
        end
    end

    @testset "runtime build cache" begin
        @test AP._ISOLATION_BUILD[] !== nothing
        AP.__init__()
        @test AP._ISOLATION_BUILD[] === nothing
    end
end
