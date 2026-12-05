using AudioPlugins, Test
include("isolation_test_utils.jl")

@testset "Offline CLAP isolation" begin
    @test AudioPlugins._isolation_supported() == expected_worker_isolation()
    if Sys.iswindows() && expected_worker_isolation()
        bundle = clap_test_bundle()
        @test any(descriptor -> descriptor.id == "ap.gain", clap_scan_isolated(bundle))
        input = [1.0, -2.0, 0.25, 0.5]
        IsolatedClapInstance(bundle; plugin_id = "ap.gain", block_size = 2, channels = 2) do instance
            @test clap_process!(instance, input; params = (0 => 0.5,)) == input .* 0.5
        end
        mktempdir() do directory
            compiler = AudioPlugins._c_compiler()
            source = joinpath(@__DIR__, "probe_clap_isolation_windows.c")
            native = joinpath(dirname(@__DIR__), "csrc")
            executable = joinpath(directory, "probe.exe")
            run(`$compiler -std=gnu11 -O2 -UNDEBUG -Wall -Wextra -Werror -municode -I $native -o $executable $source -lole32`)
            command = `$executable $(AudioPlugins._clap_isolation_build().executable) $bundle $executable`
            process = run(ignorestatus(command); wait = false)
            completed = timedwait(() -> process_exited(process), 30)
            completed === :timed_out && kill(process)
            wait(process)
            @test completed === :ok && success(process)
        end
    elseif expected_worker_isolation()
        for file in ("clap_isolation_cases.jl", "clap_isolation_reentrant.jl")
            @test run_isolation_case(file)
        end
    else
        @test_throws ArgumentError clap_scan_isolated("bundle.clap")
        @test_throws ArgumentError IsolatedClapInstance("bundle.clap")
    end
    @test AudioPlugins._graph_isolation_supported() == expected_graph_isolation()
    if expected_graph_isolation()
        @test run_isolation_case("clap_graph_isolation_cases.jl")
    else
        @test_throws ArgumentError("CLAP graph isolation requires x86_64 Linux with glibc") build_clap_graph_isolation!(@__DIR__)
    end
end
