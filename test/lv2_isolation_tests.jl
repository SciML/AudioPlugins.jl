using AudioPlugins, Test
include("isolation_test_utils.jl")

@testset "Offline LV2 isolation" begin
    @test AudioPlugins._isolation_supported() == expected_worker_isolation()
    if Sys.iswindows() && expected_worker_isolation()
        bundle = lv2_test_bundle()
        input = [0.5, -0.25, 0.75, -1.0]
        uri = "urn:audioplugins:test:gain"
        parent_path = get(ENV, "PATH", nothing)
        withenv("AUDIOPLUGINS_TEST_LV2_PATH" => bundle) do
            for path in (lv2_default_path(bundle), lv2_default_path("%AUDIOPLUGINS_TEST_LV2_PATH%"))
                worker = IsolatedLv2Instance(path; uri, block_size = length(input), timeout = 20)
                try
                    @test lv2_is_open(worker)
                    @test lv2_process!(worker, input; params = (0 => 0.5,)) == input .* 0.5
                finally
                    lv2_close!(worker)
                end
                @test !lv2_is_open(worker)
                @test get(ENV, "PATH", nothing) == parent_path
            end
        end
    elseif expected_worker_isolation()
        @test run_isolation_case("lv2_isolation_cases.jl")
    else
        @test_throws ArgumentError IsolatedLv2Instance("")
    end
    @test AudioPlugins._graph_isolation_supported() == expected_graph_isolation()
    if expected_graph_isolation()
        @test run_isolation_case("lv2_graph_preference_cases.jl")
    else
        @test_throws ArgumentError("LV2 graph isolation requires x86_64 Linux with glibc") build_lv2_graph_isolation!(@__DIR__)
    end
end
