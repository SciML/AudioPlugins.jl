using AudioPlugins, Libdl, Test, vst3sdk_jll

include("build_offline.jl")
include("isolation_resources.jl")

const SDK = (
    joinpath(vst3sdk_jll.artifact_dir, "include", "vst3sdk"),
    joinpath(vst3sdk_jll.artifact_dir, "lib", "vst3sdk"),
)
const GAIN = AudioPlugins.VST3_TEST_GAIN
const INPUT = [0.5, -0.25, 0.75, -1.0]

function expect_failure(f, operation, reason; signal = nothing)
    result = try
        f()
        nothing
    catch err
        err
    end
    @test result isa IsolatedVst3Error
    if result isa IsolatedVst3Error
        @test (result.operation, result.reason, result.exit_code, result.signal) ==
            (operation, reason, nothing, signal)
        @test occursin("isolated VST3 $operation failed", sprint(showerror, result))
    end
    return nothing
end

@testset "VST3 worker" begin
    bundle = vst3_test_bundle(SDK)
    @test AudioPlugins._VST3_ISOLATION_BUILD[] === nothing
    @test_throws ArgumentError IsolatedVst3Instance("\0")
    @test_throws ArgumentError IsolatedVst3Instance(bundle; class_id = "gain")
    @test_throws ArgumentError IsolatedVst3Instance(bundle; class_id = GAIN * "\n")
    @test_throws ArgumentError IsolatedVst3Instance(bundle; timeout = 0)
    @test_throws ArgumentError vst3_scan_isolated("")
    @test_throws ArgumentError vst3_scan_isolated(bundle; timeout = 0)
    @test AudioPlugins._VST3_ISOLATION_BUILD[] === nothing
    @test IsolatedVst3Instance(bundle; class_id = lowercase(GAIN), block_size = length(INPUT)) do worker
        vst3_process!(worker, INPUT) == INPUT
    end

    expected_classes = vst3_scan(bundle)
    vst3_open!(bundle; class_id = GAIN, block_size = length(INPUT))
    try
        @test vst3_scan_isolated(relpath(bundle)) == expected_classes
        @test vst3_is_open()
        worker = IsolatedVst3Instance(relpath(bundle); block_size = 2, channels = 2)
        try
            @test vst3_is_open(worker)
            @test vst3_process!(worker, INPUT; params = (0 => 0.5,)) == INPUT .* 2
            @test vst3_process!(worker, INPUT) == INPUT .* 2
            for params in ((1 => 0.5,), (0 => 0.5, 0 => 0.25), (0 => Inf,), (0 => -0.5,), (0 => 1.5,), (0 => 1 + (1 // 2^60),))
                @test_throws ArgumentError vst3_process!(worker, INPUT; params)
            end
            @test_throws ArgumentError vst3_process!(worker, INPUT[1:2])
            @test vst3_process!(worker, INPUT; params = (0 => 1 // 8,)) == INPUT .* 0.5
        finally
            vst3_close!(worker)
        end
        @test !vst3_is_open(worker)
        @test vst3_close!(worker) === nothing
        @test_throws ArgumentError vst3_process!(worker, INPUT)
        @test vst3_is_open()
        @test vst3_out(AudioPlugins.vst3_process(vst3_fill!(INPUT), 0, 0.25, -1, 0, -1, 0, -1, 0)) == INPUT
    finally
        vst3_close!()
    end

    mktempdir() do dir
        parameters = build_vst3_parameter_bundle(dir, SDK; flags = ["-DAP_TEST_VST3_ISOLATION"])
        IsolatedVst3Instance(parameters; class_id = GAIN, block_size = 2, channels = 2) do worker
            params = [0 => 0.125; [id => 1 / 256 for id in 1:64]; 0xF0000080 => 0.25]
            expected = [1.25, -1.25, 1.875, -5.0]
            @test vst3_process!(worker, INPUT; params) == expected
            @test_throws ArgumentError vst3_process!(worker, INPUT; params = (0xF0000100 => 0.5,))
            @test vst3_process!(worker, INPUT) == expected
        end
    end

    before = resources()
    mktempdir() do dir
        expect_failure(:scan, :host_error) do
            vst3_scan_isolated(joinpath(dir, "missing.vst3"))
        end
    end
    @test resources() == before
    expect_failure(:open, :host_error) do
        IsolatedVst3Instance(bundle; class_id = "0"^32)
    end
    @test resources() == before

    for (operation, stop, reason) in ((:process, "KILL", :worker_exit), (:process, "STOP", :timeout), (:close, "KILL", :worker_exit))
        worker = IsolatedVst3Instance(bundle; class_id = GAIN, block_size = length(INPUT), timeout = 2)
        try
            child = only(setdiff(resources().children, before.children))
            pid = Sys.isapple() ? only(macos_children(child)) : child
            run(`kill -s $stop $pid`)
            expect_failure(operation, reason; signal = 9) do
                operation === :close ? vst3_close!(worker) : vst3_process!(worker, INPUT)
            end
            @test !vst3_is_open(worker)
        finally
            vst3_close!(worker)
        end
        @test resources() == before
        @test IsolatedVst3Instance(bundle; class_id = GAIN, block_size = length(INPUT)) do fresh
            vst3_process!(fresh, INPUT; params = (0 => 0.5,)) == INPUT .* 2
        end
        @test resources() == before
    end
end
