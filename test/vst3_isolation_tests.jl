using AudioPlugins, Test
include("isolation_test_utils.jl")

@testset "Offline VST3 isolation" begin
    @test AudioPlugins._isolation_supported() == expected_worker_isolation()
    if expected_worker_isolation()
        @test run_isolation_case("vst3_isolation_cases.jl"; timeout = 120)
    else
        @test_throws ArgumentError IsolatedVst3Instance("")
        @test_throws ArgumentError vst3_scan_isolated("")
    end
end
