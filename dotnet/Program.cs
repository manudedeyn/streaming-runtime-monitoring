using Microsoft.Azure.Functions.Worker;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Hosting;
using StreamMonitor;

var host = new HostBuilder()
    .ConfigureFunctionsWorkerDefaults()
    .ConfigureServices(services =>
    {
        services.AddApplicationInsightsTelemetryWorkerService();
        services.ConfigureFunctionsApplicationInsights();
        // SnapshotStore: thread-safe, written by worker, read by HTTP functions.
        services.AddSingleton<SnapshotStore>();

        // StreamWorkerService: holds the live parser session in memory.
        // Registered as both a typed singleton (so Functions can inject it)
        // and as IHostedService (so the host starts/stops it).
        services.AddSingleton<StreamWorkerService>();
        services.AddHostedService(sp => sp.GetRequiredService<StreamWorkerService>());
    })
    .Build();

host.Run();
