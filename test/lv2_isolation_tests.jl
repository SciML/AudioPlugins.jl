using AudioPlugins, Test

@testset "Offline LV2 isolation" begin
    if Sys.islinux() && Sys.ARCH in (:x86_64, :aarch64) && endswith(Sys.MACHINE, "-gnu")
        project = dirname(Base.active_project())
        cases = joinpath(@__DIR__, "lv2_isolation_cases.jl")
        command = `bash -c 'ulimit -c 0 && exec "$@"' _ timeout --verbose --signal=KILL 90s $(Base.julia_cmd()) --project=$project --threads=2 $cases`
        @test success(run(ignorestatus(command)))
    else
        @test_throws ArgumentError IsolatedLv2Instance("")
        @test_throws ArgumentError build_lv2_graph_isolation!(@__DIR__)
    end
end
