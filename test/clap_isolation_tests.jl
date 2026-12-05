using AudioPlugins, Test
include("isolation_test_utils.jl")

@testset "Offline CLAP isolation" begin
    @test AudioPlugins._isolation_supported() == expected_worker_isolation()
    if expected_worker_isolation()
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
