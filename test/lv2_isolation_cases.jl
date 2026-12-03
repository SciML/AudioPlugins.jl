using AudioPlugins, Test

const GAIN = "urn:audioplugins:test:gain"
const INPUT = [0.5, -0.25, 1.0, -0.5]
const MODE = "AP_LV2_TEST_FAULT"

function build_fault_bundle(dir)
    source = joinpath(@__DIR__, "plugins")
    bundle = mkpath(joinpath(dir, "fault.lv2"))
    binary = joinpath(bundle, "fault.so")
    run(`$(AudioPlugins._c_compiler()) -std=gnu11 -O2 -fPIC -shared -DAP_TEST_LV2_ISOLATION -o $binary $(joinpath(source, "ap_test_lv2.c"))`)
    cp(joinpath(source, "ap_test_lv2.ttl"), joinpath(bundle, "fault.ttl"))
    write(
        joinpath(bundle, "manifest.ttl"), """
        @prefix lv2: <http://lv2plug.in/ns/lv2core#> .
        @prefix rdfs: <http://www.w3.org/2000/01/rdf-schema#> .
        <$GAIN> a lv2:Plugin ; lv2:binary <fault.so> ; rdfs:seeAlso <fault.ttl> .
        """
    )
    return lv2_default_path(dir)
end

function expect_failure(f, operation, reason; exit_code = nothing, signal = nothing)
    result = try
        f()
        nothing
    catch err
        err
    end
    @test result isa IsolatedLv2Error
    if result isa IsolatedLv2Error
        @test (result.operation, result.reason, result.exit_code, result.signal) ==
            (operation, reason, exit_code, signal)
        @test occursin("isolated LV2 $operation failed", sprint(showerror, result))
    end
    return nothing
end

@testset "LV2 worker" begin
    mktempdir() do dir
        path = build_fault_bundle(dir)
        ordinary = lv2_default_path(lv2_test_bundle())
        @test AudioPlugins._LV2_ISOLATION_BUILD[] === nothing
        @test_throws ArgumentError IsolatedLv2Instance("\0")
        @test_throws ArgumentError IsolatedLv2Instance(path; uri = "\0")
        @test_throws ArgumentError IsolatedLv2Instance(path; timeout = 0)
        @test AudioPlugins._LV2_ISOLATION_BUILD[] === nothing

        lv2_open!(ordinary; uri = GAIN, block_size = length(INPUT))
        try
            worker = IsolatedLv2Instance(path; uri = GAIN, block_size = length(INPUT))
            try
                @test lv2_is_open(worker)
                @test lv2_process!(worker, INPUT; params = (0 => 0.5,)) == INPUT .* 0.5
                @test lv2_process!(worker, INPUT) == INPUT .* 0.5
                for params in ((1 => 0.5,), (0 => 0.5, 0 => 0.25), (0 => Inf,), (0 => floatmax(Float64),))
                    @test_throws ArgumentError lv2_process!(worker, INPUT; params)
                end
                @test_throws ArgumentError lv2_process!(worker, INPUT[1:2])
                @test lv2_process!(worker, INPUT; params = (0 => 0.25,)) == INPUT .* 0.25
            finally
                lv2_close!(worker)
            end
            @test !lv2_is_open(worker)
            @test lv2_close!(worker) === nothing
            @test_throws ArgumentError lv2_process!(worker, INPUT)
            @test lv2_is_open()
            @test lv2_out(AudioPlugins.lv2_process(lv2_fill!(INPUT), 0, 0.75, -1, 0, -1, 0, -1, 0)) == INPUT .* 0.75
        finally
            lv2_close!()
        end

        @test IsolatedLv2Instance(ordinary; uri = "urn:audioplugins:test:merge", block_size = 2, channels = 2) do worker
            lv2_process!(worker, [1.0, 3.0, -2.0, 0.5]) == [4.0, 4.0, -1.5, -1.5]
        end

        alias = joinpath(mkpath(joinpath(dir, "elsewhere")), "alias")
        symlink(mkpath(joinpath(dir, "child")), alias)
        relative_path = lv2_default_path(joinpath(relpath(alias), ".."))
        loader_path = joinpath(dir, "plugin's libraries")
        withenv(
            "LD_LIBRARY_PATH" => loader_path, "AP_LV2_TEST_REQUIRE_PATH" => ":" * loader_path,
            "AP_LV2_TEST_PATH" => dir, "HOME" => dir, "LV2_PATH" => path
        ) do
            for search_path in (relative_path, lv2_default_path(raw"$AP_LV2_TEST_PATH"), lv2_default_path("~"), "")
                IsolatedLv2Instance(search_path; uri = GAIN) do worker
                    @test lv2_is_open(worker)
                    @test ENV["LD_LIBRARY_PATH"] == loader_path
                end
            end
        end

        withenv(MODE => "open") do
            expect_failure(:open, :worker_exit; exit_code = 86) do
                IsolatedLv2Instance(path; uri = GAIN)
            end
        end
        expect_failure(:open, :host_error) do
            IsolatedLv2Instance(path; uri = "urn:audioplugins:test:missing")
        end
        for (mode, reason, signal) in (("process", :worker_exit, 6), ("timeout", :timeout, 9))
            withenv(MODE => mode) do
                worker = IsolatedLv2Instance(path; uri = GAIN, block_size = length(INPUT), timeout = 2)
                try
                    expect_failure(:process, reason; signal) do
                        lv2_process!(worker, INPUT)
                    end
                    @test !lv2_is_open(worker)
                finally
                    lv2_close!(worker)
                end
            end
            @test IsolatedLv2Instance(path; uri = GAIN, block_size = length(INPUT)) do worker
                lv2_process!(worker, INPUT; params = (0 => 0.5,)) == INPUT .* 0.5
            end
        end
        withenv(MODE => "close") do
            expect_failure(:close, :worker_exit; exit_code = 86) do
                IsolatedLv2Instance(path; uri = GAIN) do worker
                    @test lv2_is_open(worker)
                end
            end
        end
    end
end

if Sys.ARCH === :x86_64
    include("lv2_graph_isolation_cases.jl")
else
    @test_throws ArgumentError build_lv2_graph_isolation!(@__DIR__)
end
