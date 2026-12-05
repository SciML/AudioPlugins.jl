using AudioPlugins, Test

@testset "Offline VST3 isolation" begin
    if Sys.islinux() && Sys.ARCH in (:x86_64, :aarch64) && endswith(Sys.MACHINE, "-gnu")
        project = dirname(Base.active_project())
        cases = joinpath(@__DIR__, "vst3_isolation_cases.jl")
        command = `timeout --verbose --signal=KILL 120s $(Base.julia_cmd()) --project=$project --threads=2 $cases`
        @test success(run(ignorestatus(command)))
    else
        @test_throws ArgumentError IsolatedVst3Instance("")
        @test_throws ArgumentError vst3_scan_isolated("")
    end
end
