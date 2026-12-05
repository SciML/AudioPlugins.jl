using AudioPlugins, Test

@testset "Offline LV2 isolation" begin
    if Sys.islinux() && Sys.ARCH in (:x86_64, :aarch64) && endswith(Sys.MACHINE, "-gnu")
        project = dirname(Base.active_project())
        cases = if Sys.ARCH === :x86_64
            ("lv2_isolation_cases.jl", "lv2_graph_preference_cases.jl")
        else
            ("lv2_isolation_cases.jl",)
        end
        for file in cases
            script = joinpath(@__DIR__, file)
            command = `bash -c 'ulimit -c 0 && exec "$@"' _ timeout --verbose --signal=KILL 90s $(Base.julia_cmd()) --project=$project --threads=2 $script`
            @test success(run(ignorestatus(command)))
        end
    else
        @test_throws ArgumentError IsolatedLv2Instance("")
        @test_throws ArgumentError build_lv2_graph_isolation!(@__DIR__)
    end
end
