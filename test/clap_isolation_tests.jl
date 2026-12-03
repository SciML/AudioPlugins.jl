using AudioPlugins, Test
include("isolation_test_utils.jl")

@testset "Offline CLAP isolation" begin
    if AudioPlugins._isolation_supported()
        for file in ("clap_isolation_cases.jl", "clap_isolation_reentrant.jl")
            @test run_isolation_case(file)
        end
    else
        @test_throws ArgumentError clap_scan_isolated("bundle.clap")
        @test_throws ArgumentError IsolatedClapInstance("bundle.clap")
    end
    if AudioPlugins._graph_isolation_supported()
        @test run_isolation_case("clap_graph_isolation_cases.jl")
    else
        @test_throws ArgumentError("CLAP graph isolation requires x86_64 Linux with glibc") build_clap_graph_isolation!(@__DIR__)
    end
end
