using AudioPlugins, Test

@testset "reentrant close during isolated processing" begin
    bundle = clap_test_bundle()
    samples = [0.5, -1.0, 0.25, 0.75]
    clap_open!(bundle; plugin_id = "ap.gain", block_size = 4)
    try
        IsolatedClapInstance(bundle; block_size = 4) do host
            params = (
                begin
                    clap_close!(host)
                    0 => value
                end for value in (0.5,)
            )
            @test_throws ArgumentError("isolated CLAP instance is closed") clap_process!(host, samples; params)
            @test !clap_is_open(host)
        end
        @test clap_is_open()
        token = clap_fill!(samples)
        output = AudioPlugins.clp_process(token, 0, 0.5, -1, 0, -1, 0, -1, 0)
        @test clap_out(output) == samples .* 0.5
    finally
        clap_close!()
    end
end
