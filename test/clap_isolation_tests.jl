using AudioPlugins, Test

@testset "Offline CLAP isolation" begin
    if Sys.islinux() && Sys.ARCH === :x86_64 && endswith(Sys.MACHINE, "-gnu")
        project = dirname(Base.active_project())
        for file in ("clap_isolation_cases.jl", "clap_isolation_reentrant.jl", "clap_graph_isolation_cases.jl")
            cases = joinpath(@__DIR__, file)
            command = `bash -c 'ulimit -c 0 && exec "$@"' _ timeout --verbose --signal=KILL 90s $(Base.julia_cmd()) --project=$project --threads=2 $cases`
            @test success(run(ignorestatus(command)))
        end
    elseif Sys.iswindows() && Sys.ARCH === :x86_64
        @test_throws ArgumentError build_clap_graph_isolation!(@__DIR__)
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
            run(`$compiler -std=gnu11 -O2 -UNDEBUG -Wall -Wextra -Werror -municode -I $native -o $executable $source $(joinpath(native, "clap_isolation_client.c")) -lole32`)
            command = `$executable $(AudioPlugins._clap_isolation_build().executable) $bundle $executable`
            process = run(ignorestatus(command); wait = false)
            completed = timedwait(() -> process_exited(process), 30)
            completed === :timed_out && kill(process)
            wait(process)
            @test completed === :ok && success(process)
        end
    else
        @test_throws ArgumentError clap_scan_isolated("bundle.clap")
        @test_throws ArgumentError IsolatedClapInstance("bundle.clap")
        @test_throws ArgumentError build_clap_graph_isolation!(@__DIR__)
    end
end
