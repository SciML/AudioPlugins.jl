using AudioPlugins, Test

@testset "Offline VST3 isolation" begin
    if Sys.islinux() && Sys.ARCH === :x86_64 && endswith(Sys.MACHINE, "-gnu")
        project = dirname(Base.active_project())
        for (file, deadline) in (("vst3_isolation_cases.jl", "120s"), ("vst3_graph_isolation_cases.jl", "180s"))
            cases = joinpath(@__DIR__, file)
            command = `timeout --verbose --signal=KILL $deadline $(Base.julia_cmd()) --project=$project --threads=2 $cases`
            @test success(run(ignorestatus(command)))
        end
    else
        @test_throws ArgumentError IsolatedVst3Instance("")
        @test_throws ArgumentError vst3_scan_isolated("")
        @test_throws ArgumentError build_vst3_graph_isolation!("", "")
    end
end
