using AudioPlugins, Test

@testset "Offline LV2 isolation" begin
    if Sys.islinux() && Sys.ARCH === :x86_64 && endswith(Sys.MACHINE, "-gnu")
        project = dirname(Base.active_project())
        for file in ("lv2_isolation_cases.jl", "lv2_graph_preference_cases.jl")
            cases = joinpath(@__DIR__, file)
            command = `bash -c 'ulimit -c 0 && exec "$@"' _ timeout --verbose --signal=KILL 90s $(Base.julia_cmd()) --project=$project --threads=2 $cases`
            @test success(run(ignorestatus(command)))
        end
    elseif Sys.iswindows() && Sys.ARCH === :x86_64
        @test_throws ArgumentError build_lv2_graph_isolation!(@__DIR__)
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
    else
        @test_throws ArgumentError IsolatedLv2Instance("")
        @test_throws ArgumentError build_lv2_graph_isolation!(@__DIR__)
    end
end
