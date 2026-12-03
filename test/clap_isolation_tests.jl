using AudioPlugins, Test

@testset "Offline CLAP isolation" begin
    if Sys.islinux() && Sys.ARCH === :x86_64 && endswith(Sys.MACHINE, "-gnu")
        project = dirname(Base.active_project())
        for file in ("clap_isolation_cases.jl", "clap_isolation_reentrant.jl", "clap_graph_isolation_cases.jl")
            cases = joinpath(@__DIR__, file)
            command = `bash -c 'ulimit -c 0 && exec "$@"' _ timeout --verbose --signal=KILL 90s $(Base.julia_cmd()) --project=$project --threads=2 $cases`
            @test success(run(ignorestatus(command)))
        end
    else
        @test_throws ArgumentError clap_scan_isolated("bundle.clap")
        @test_throws ArgumentError IsolatedClapInstance("bundle.clap")
        @test_throws ArgumentError build_clap_graph_isolation!(@__DIR__)
    end
end
