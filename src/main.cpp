#include "communication.h"
#include "dedup_protocol.h"
#include "key_exchange.h"
#include "network.h"

#include <openssl/rand.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cctype>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

using namespace paperdedup;

namespace {

enum class Role {
    Cloud,
    Provider,
};

enum class MessageKind : std::uint64_t {
    Hello = 1,
    PrimaryTable = 2,
    NoAuxiliary = 3,
    AuxiliaryRequest = 4,
    AuxiliaryTable = 5,
    Done = 6,
    ReadyOnline = 7,
    StartOnline = 8,
};

constexpr std::uint64_t kWireProtocolVersion = 1;
struct Cli {
    std::size_t n = 1024;
    std::size_t nn = 10;
    std::size_t k = 3;
    std::size_t d = 3;
    std::size_t bits = 64;
    std::size_t shared = std::numeric_limits<std::size_t>::max();
    double overlapRatio = -1.0;
    double alpha = 1.3;
    double auxAlpha = 0.4;
    std::string networkProfile = "none";
    double bandwidthMbps = 0.0;
    double latencyMs = 0.0;
    std::uint64_t seed = 0x4d5053555f444544ULL;
    Role role = Role::Cloud;
    std::size_t partyIdx = std::numeric_limits<std::size_t>::max();
    std::string host = "127.0.0.1";
    std::uint16_t port = 12120;
    bool verbose = false;
    bool help = false;
    bool nSet = false;
    bool nnSet = false;
    bool roleSet = false;
    bool overlapSet = false;
    bool bandwidthSet = false;
    bool latencySet = false;
};

struct Hello {
    std::size_t providerIdx = 0;
    std::size_t providerCount = 0;
    std::size_t hashCount = 0;
    std::size_t primaryBuckets = 0;
    std::size_t itemBits = 0;
    std::size_t itemCount = 0;
    std::uint64_t seed = 0;
};

struct AuxiliaryRequest {
    bool used = false;
    std::size_t primaryBuckets = 0;
    std::size_t auxiliaryBuckets = 0;
    std::size_t unresolvedCount = 0;
    AuxiliaryRequestEncoding encoding = AuxiliaryRequestEncoding::IndexList;
    std::vector<unsigned char> unresolvedMap;
};

struct ProviderInput {
    std::size_t providerCount = 0;
    std::size_t totalItems = 0;
    std::vector<Item> items;
};

struct RunReport {
    std::unordered_set<Item> output;
    std::vector<std::size_t> primaryUnresolvedBuckets;
    std::vector<std::size_t> auxiliaryUnresolvedBuckets;
    std::size_t primaryBucketCount = 0;
    std::size_t auxiliaryBucketCount = 0;
    std::size_t auxiliarySizingItems = 0;
    std::size_t primaryPeeledCount = 0;
    std::size_t auxiliaryPeeledCount = 0;
    bool auxiliaryUsed = false;

    bool success() const
    {
        return auxiliaryUsed ? auxiliaryUnresolvedBuckets.empty() : primaryUnresolvedBuckets.empty();
    }
};

std::size_t parseSize(const char* value)
{
    return static_cast<std::size_t>(std::stoull(value));
}

std::uint64_t parseU64(const char* value)
{
    return static_cast<std::uint64_t>(std::stoull(value));
}

std::uint16_t parsePort(const char* value)
{
    const auto port = parseSize(value);
    if (port == 0 || port > std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument("port must be in [1, 65535]");
    }
    return static_cast<std::uint16_t>(port);
}

Role parseRole(const char* value)
{
    const std::string text = value;
    if (text == "cloud" || text == "server") {
        return Role::Cloud;
    }
    if (text == "provider" || text == "party") {
        return Role::Provider;
    }
    throw std::invalid_argument("role must be cloud/server or provider/party");
}


std::string lowercase(std::string text)
{
    for (auto& ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

bool isSupportedElementBits(std::size_t bits)
{
    return bits == 64;
}

std::size_t bucketWireBits(std::size_t elementBits)
{
    return 3 * elementBits;
}

void applyNetworkProfile(Cli& cli)
{
    const auto profile = lowercase(cli.networkProfile);
    if (profile == "none" || profile == "local") {
        if (!cli.bandwidthSet) {
            cli.bandwidthMbps = 0.0;
        }
        if (!cli.latencySet) {
            cli.latencyMs = 0.0;
        }
    } else if (profile == "lan") {
        if (!cli.bandwidthSet) {
            cli.bandwidthMbps = 10000.0;
        }
        if (!cli.latencySet) {
            cli.latencyMs = 0.5;
        }
    } else if (profile == "wan" || profile == "wan100") {
        if (!cli.bandwidthSet) {
            cli.bandwidthMbps = 100.0;
        }
        if (!cli.latencySet) {
            cli.latencyMs = 90.0;
        }
    } else if (profile == "wan50") {
        if (!cli.bandwidthSet) {
            cli.bandwidthMbps = 50.0;
        }
        if (!cli.latencySet) {
            cli.latencyMs = 90.0;
        }
    } else {
        throw std::invalid_argument("network profile must be none/local, lan, wan50, wan100, or wan");
    }

    if (cli.bandwidthMbps < 0.0) {
        throw std::invalid_argument("-bandwidthMbps must be non-negative; 0 means unlimited");
    }
    if (cli.latencyMs < 0.0) {
        throw std::invalid_argument("-latencyMs must be non-negative");
    }
    cli.networkProfile = profile;
}

std::string formatBytes(std::size_t bytes)
{
    std::ostringstream oss;
    oss << bytes << " bytes (" << std::fixed << std::setprecision(3)
        << static_cast<double>(bytes) / 1024.0 / 1024.0 << " MiB)";
    return oss.str();
}

double elapsedMilliseconds(std::chrono::steady_clock::time_point begin,
                           std::chrono::steady_clock::time_point end)
{
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

Cli parseArgs(int argc, char** argv)
{
    constexpr std::size_t minLogN = 10;
    constexpr std::size_t maxLogN = 20;
    Cli cli;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto requireValue = [&](const std::string& name) -> const char* {
            if (i + 1 >= argc) {
                throw std::invalid_argument("missing value for " + name);
            }
            return argv[++i];
        };

        if (arg == "-h" || arg == "--help") {
            cli.help = true;
        } else if (arg == "-n") {
            cli.n = parseSize(requireValue(arg));
            cli.nSet = true;
        } else if (arg == "-nn") {
            cli.nn = parseSize(requireValue(arg));
            if (cli.nn < minLogN || cli.nn > maxLogN) {
                throw std::invalid_argument("-nn must be in [10, 20]");
            }
            cli.n = static_cast<std::size_t>(1ULL << cli.nn);
            cli.nnSet = true;
        } else if (arg == "-k") {
            cli.k = parseSize(requireValue(arg));
        } else if (arg == "-d") {
            cli.d = parseSize(requireValue(arg));
        } else if (arg == "-bits") {
            cli.bits = parseSize(requireValue(arg));
        } else if (arg == "-shared") {
            cli.shared = parseSize(requireValue(arg));
        } else if (arg == "-overlap" || arg == "-overlapRatio") {
            cli.overlapRatio = std::stod(requireValue(arg));
            cli.overlapSet = true;
        } else if (arg == "-alpha") {
            cli.alpha = std::stod(requireValue(arg));
        } else if (arg == "-auxAlpha") {
            cli.auxAlpha = std::stod(requireValue(arg));
        } else if (arg == "-net" || arg == "-network" || arg == "-networkProfile") {
            cli.networkProfile = requireValue(arg);
        } else if (arg == "-bandwidthMbps") {
            cli.bandwidthMbps = std::stod(requireValue(arg));
            cli.bandwidthSet = true;
        } else if (arg == "-latencyMs") {
            cli.latencyMs = std::stod(requireValue(arg));
            cli.latencySet = true;
        } else if (arg == "-role" || arg == "-mode") {
            cli.role = parseRole(requireValue(arg));
            cli.roleSet = true;
        } else if (arg == "-r" || arg == "-party" || arg == "-partyIdx") {
            cli.partyIdx = parseSize(requireValue(arg));
        } else if (arg == "-host") {
            cli.host = requireValue(arg);
        } else if (arg == "-port") {
            cli.port = parsePort(requireValue(arg));
        } else if (arg == "-seed") {
            cli.seed = parseU64(requireValue(arg));
        } else if (arg == "-verbose") {
            cli.verbose = true;
        } else {
            throw std::invalid_argument("unknown argument: " + arg);
        }
    }

    applyNetworkProfile(cli);

    if (cli.nSet && cli.nnSet) {
        throw std::invalid_argument("use either -n or -nn, not both");
    }
    if (cli.shared != std::numeric_limits<std::size_t>::max() && cli.overlapSet) {
        throw std::invalid_argument("use either -shared or -overlap, not both");
    }
    if (cli.overlapSet && (cli.overlapRatio < 0.0 || cli.overlapRatio > 1.0)) {
        throw std::invalid_argument("-overlap must be in [0, 1]");
    }
    if (cli.alpha <= 0.0) {
        throw std::invalid_argument("-alpha must be positive");
    }
    if (cli.auxAlpha <= 0.0) {
        throw std::invalid_argument("-auxAlpha must be positive");
    }
    if (!isSupportedElementBits(cli.bits)) {
        throw std::invalid_argument("-bits must be 64");
    }
    if (!cli.help && !cli.roleSet) {
        throw std::invalid_argument("missing -role cloud or -role provider");
    }
    if (cli.role == Role::Provider && cli.partyIdx == std::numeric_limits<std::size_t>::max()) {
        throw std::invalid_argument("provider mode requires -r <party index>");
    }
    const auto minN = static_cast<std::size_t>(1ULL << minLogN);
    const auto maxN = static_cast<std::size_t>(1ULL << maxLogN);
    if (cli.n < minN || cli.n > maxN) {
        throw std::invalid_argument("demo dataset size -n must be in [2^10, 2^20]");
    }
    return cli;
}

void printHelp()
{
    std::cout
        << "priv_dedup: IBLT-based anonymous exact deduplication prototype\n\n"
        << "Flags:\n"
        << "  -role <R>       cloud/server or provider/party (required)\n"
        << "                  aliases: -mode; provider mode requires -r\n"
        << "  -r <I>          provider index in [0, K), used by -role provider\n"
        << "  -host <ADDR>    cloud IPv4 address for provider mode (default 127.0.0.1)\n"
        << "  -port <P>       TCP port for cloud/provider mode (default 12120)\n"
        << "  -n <M>          demo set size per provider, paper m (default 1024)\n"
        << "  -nn <E>         set demo size to m = 2^E, E in [10, 20]\n"
        << "  -k <K>          number of providers, paper n (default 3)\n"
        << "  -d <D>          number of IBLT hash functions (default 3)\n"
        << "  -bits <B>       element bit length; only 64 is supported (default 64)\n"
        << "  -shared <S>     items shared by all demo providers (default M/2)\n"
        << "  -overlap <R>    overlap ratio in [0,1]; shared items = round(R*M)\n"
        << "  -alpha <A>      primary bucket multiplier over total items n*m (default 1.3)\n"
        << "  -auxAlpha <A>   auxiliary table bucket multiplier over residual-size estimate (default 0.4)\n"
        << "  -net <P>        network profile: none/local, lan, wan50, wan100, wan\n"
        << "  -bandwidthMbps <M>  send bandwidth cap; 0 means unlimited\n"
        << "  -latencyMs <M>  one-way delay added on application writes\n"
        << "  -seed <S>       deterministic seed (default fixed)\n"
        << "  -verbose        print extra decoding details\n"
        << "  -h              print help\n";
}

std::size_t resolveSharedCount(const Cli& cli)
{
    const auto shared = cli.shared != std::numeric_limits<std::size_t>::max()
                            ? cli.shared
                            : (cli.overlapSet
                                   ? sharedCountForOverlap(cli.n, cli.overlapRatio)
                                   : cli.n / 2);
    if (shared > cli.n) {
        throw std::invalid_argument("shared item count cannot exceed per-provider set size");
    }
    return shared;
}

std::size_t effectivePrimaryBuckets(const Cli& cli, std::size_t totalItems)
{
    return std::max<std::size_t>(cli.d + 1,
                                 static_cast<std::size_t>(std::ceil(cli.alpha * static_cast<double>(totalItems))));
}

std::size_t estimateAuxiliarySizingItems(std::size_t totalProviderItems,
                                         std::size_t hashCount,
                                         std::size_t unresolvedBuckets)
{
    if (unresolvedBuckets == 0) {
        return 0;
    }

    const auto residualUpperBound =
        unresolvedBuckets > (std::numeric_limits<std::size_t>::max() / hashCount)
            ? std::numeric_limits<std::size_t>::max()
            : hashCount * unresolvedBuckets;
    return std::max<std::size_t>(1, std::min(totalProviderItems, residualUpperBound));
}

std::size_t expectedDemoUnionSize(const Cli& cli)
{
    const auto shared = resolveSharedCount(cli);
    return cli.k * cli.n - (cli.k - 1) * shared;
}

ProtocolParams makeBaseParams(const Cli& cli, std::size_t providerCount)
{
    ProtocolParams params;
    params.providerCount = providerCount;
    params.hashCount = cli.d;
    params.auxiliaryLoadFactor = cli.auxAlpha;
    params.seed = cli.seed;
    params.itemBits = cli.bits;
    return params;
}

ProtocolParams makeResolvedCloudParams(const Cli& cli)
{
    auto params = makeBaseParams(cli, cli.k);
    params.primaryBuckets = effectivePrimaryBuckets(cli, cli.k * cli.n);
    return params;
}

ProviderInput loadProviderInput(const Cli& cli)
{
    const auto shared = resolveSharedCount(cli);
    ProviderInput input;
    input.providerCount = cli.k;
    input.totalItems = cli.k * cli.n;
    input.items = makeDemoProviderSet(cli.k, cli.n, cli.bits, shared, cli.seed, cli.partyIdx);
    return input;
}

ProtocolParams makeResolvedProviderParams(const Cli& cli, const ProviderInput& input)
{
    auto params = makeBaseParams(cli, input.providerCount);
    params.primaryBuckets = effectivePrimaryBuckets(cli, input.totalItems);
    return params;
}

void printCloudSummary(const Cli& cli,
                             const ProtocolParams& params,
                             std::size_t totalProviderItems)
{
    std::cout << "providers: " << params.providerCount << "\n";
    std::cout << "paper n (providers): " << params.providerCount << "\n";
    std::cout << "hash functions d: " << params.hashCount << "\n";
    std::cout << "element bit length: " << params.itemBits << "\n";
    std::cout << "field modulus q: " << Field::modulus() << "\n";
    std::cout << "bucket logical wire size: " << bucketWireBits(params.itemBits) << " bits\n";
    std::cout << "provider items reported: " << totalProviderItems << "\n";
    std::cout << "network profile: " << cli.networkProfile << "\n";
    std::cout << "network bandwidth cap: " << cli.bandwidthMbps << " Mbps\n";
    std::cout << "network one-way latency: " << cli.latencyMs << " ms/message\n";
    const auto shared = resolveSharedCount(cli);
    std::cout << "demo set size per provider: " << cli.n << "\n";
    std::cout << "paper m (items per provider): " << cli.n << "\n";
    std::cout << "demo overlap shared items: " << shared << "\n";
    std::cout << "demo overlap ratio: " << std::fixed << std::setprecision(6)
              << static_cast<double>(shared) / static_cast<double>(cli.n) << "\n";
}

void sendKind(TcpSocket& socket, MessageKind kind)
{
    sendU64(socket, static_cast<std::uint64_t>(kind));
}

MessageKind recvKind(TcpSocket& socket)
{
    const auto value = recvU64(socket);
    switch (value) {
    case static_cast<std::uint64_t>(MessageKind::Hello):
    case static_cast<std::uint64_t>(MessageKind::PrimaryTable):
    case static_cast<std::uint64_t>(MessageKind::NoAuxiliary):
    case static_cast<std::uint64_t>(MessageKind::AuxiliaryRequest):
    case static_cast<std::uint64_t>(MessageKind::AuxiliaryTable):
    case static_cast<std::uint64_t>(MessageKind::Done):
    case static_cast<std::uint64_t>(MessageKind::ReadyOnline):
    case static_cast<std::uint64_t>(MessageKind::StartOnline):
        return static_cast<MessageKind>(value);
    default:
        throw std::runtime_error("received unknown network message kind");
    }
}

void expectKind(TcpSocket& socket, MessageKind expected)
{
    const auto actual = recvKind(socket);
    if (actual != expected) {
        throw std::runtime_error("received unexpected network message kind");
    }
}

void sendHello(TcpSocket& socket,
               std::size_t providerIdx,
               std::size_t itemCount,
               const ProtocolParams& params)
{
    sendKind(socket, MessageKind::Hello);
    sendU64(socket, kWireProtocolVersion);
    sendU64(socket, providerIdx);
    sendU64(socket, params.providerCount);
    sendU64(socket, params.hashCount);
    sendU64(socket, params.primaryBuckets);
    sendU64(socket, params.itemBits);
    sendU64(socket, itemCount);
    sendU64(socket, params.seed);
}

Hello recvHello(TcpSocket& socket)
{
    expectKind(socket, MessageKind::Hello);
    const auto version = recvU64(socket);
    if (version != kWireProtocolVersion) {
        throw std::runtime_error("wire protocol version mismatch");
    }

    Hello hello;
    hello.providerIdx = static_cast<std::size_t>(recvU64(socket));
    hello.providerCount = static_cast<std::size_t>(recvU64(socket));
    hello.hashCount = static_cast<std::size_t>(recvU64(socket));
    hello.primaryBuckets = static_cast<std::size_t>(recvU64(socket));
    hello.itemBits = static_cast<std::size_t>(recvU64(socket));
    hello.itemCount = static_cast<std::size_t>(recvU64(socket));
    hello.seed = recvU64(socket);
    return hello;
}

void validateHello(const Hello& hello, const ProtocolParams& params)
{
    if (hello.providerIdx >= params.providerCount) {
        throw std::runtime_error("provider index out of range in hello");
    }
    if (hello.providerCount != params.providerCount ||
        hello.hashCount != params.hashCount ||
        hello.primaryBuckets != params.primaryBuckets ||
        hello.itemBits != params.itemBits ||
        hello.seed != params.seed) {
        throw std::runtime_error("provider parameters do not match cloud");
    }
}

void sendIndexVector(TcpSocket& socket, const std::vector<std::size_t>& indices)
{
    sendU64(socket, indices.size());
    for (auto index : indices) {
        sendU64(socket, index);
    }
}

std::vector<std::size_t> recvIndexVector(TcpSocket& socket)
{
    const auto count = static_cast<std::size_t>(recvU64(socket));
    std::vector<std::size_t> indices;
    indices.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        indices.push_back(static_cast<std::size_t>(recvU64(socket)));
    }
    return indices;
}

void sendAuxiliaryRequest(TcpSocket& socket,
                          std::size_t primaryBuckets,
                          std::size_t auxiliaryBuckets,
                          AuxiliaryRequestEncoding encoding,
                          const std::vector<std::size_t>& unresolvedBuckets)
{
    sendKind(socket, MessageKind::AuxiliaryRequest);
    sendU64(socket, primaryBuckets);
    sendU64(socket, auxiliaryBuckets);
    sendU64(socket, static_cast<std::uint64_t>(encoding));
    sendU64(socket, unresolvedBuckets.size());

    if (encoding == AuxiliaryRequestEncoding::IndexList) {
        sendIndexVector(socket, unresolvedBuckets);
    } else if (encoding == AuxiliaryRequestEncoding::Bitmap) {
        sendBytes(socket, encodeBitmap(unresolvedBuckets, primaryBuckets));
    } else {
        throw std::runtime_error("auxiliary request must use a concrete encoding");
    }
}

AuxiliaryRequest recvAuxiliaryControl(TcpSocket& socket)
{
    const auto kind = recvKind(socket);
    if (kind == MessageKind::NoAuxiliary) {
        return AuxiliaryRequest{};
    }
    if (kind != MessageKind::AuxiliaryRequest) {
        throw std::runtime_error("expected auxiliary control message");
    }

    AuxiliaryRequest request;
    request.used = true;
    request.primaryBuckets = static_cast<std::size_t>(recvU64(socket));
    request.auxiliaryBuckets = static_cast<std::size_t>(recvU64(socket));
    request.encoding = static_cast<AuxiliaryRequestEncoding>(recvU64(socket));
    request.unresolvedCount = static_cast<std::size_t>(recvU64(socket));

    if (request.encoding == AuxiliaryRequestEncoding::IndexList) {
        const auto indices = recvIndexVector(socket);
        if (indices.size() != request.unresolvedCount) {
            throw std::runtime_error("unresolved index payload size mismatch");
        }
        request.unresolvedMap.assign(request.primaryBuckets, 0);
        for (auto index : indices) {
            if (index >= request.primaryBuckets) {
                throw std::runtime_error("unresolved index out of range");
            }
            request.unresolvedMap[index] = 1;
        }
    } else if (request.encoding == AuxiliaryRequestEncoding::Bitmap) {
        request.unresolvedMap = bitmapToMap(recvBytes(socket), request.primaryBuckets);
    } else {
        throw std::runtime_error("unknown auxiliary request encoding");
    }
    return request;
}

void sendDone(TcpSocket& socket,
              bool success,
              std::size_t outputSize,
              std::size_t auxiliaryUnresolvedBuckets)
{
    sendKind(socket, MessageKind::Done);
    sendU64(socket, success ? 1 : 0);
    sendU64(socket, outputSize);
    sendU64(socket, auxiliaryUnresolvedBuckets);
}

struct DoneMessage {
    bool success = false;
    std::size_t outputSize = 0;
    std::size_t auxiliaryUnresolvedBuckets = 0;
};

DoneMessage recvDone(TcpSocket& socket)
{
    expectKind(socket, MessageKind::Done);
    DoneMessage done;
    done.success = recvU64(socket) != 0;
    done.outputSize = static_cast<std::size_t>(recvU64(socket));
    done.auxiliaryUnresolvedBuckets = static_cast<std::size_t>(recvU64(socket));
    return done;
}

void addTableToSum(std::vector<Bucket>& sum, const std::vector<Bucket>& table)
{
    if (sum.size() != table.size()) {
        throw std::runtime_error("received bucket table with unexpected size");
    }
    for (std::size_t bucket = 0; bucket < sum.size(); ++bucket) {
        sum[bucket].add(table[bucket]);
    }
}

int runProvider(const Cli& cli)
{
    const auto input = loadProviderInput(cli);
    const auto runBegin = std::chrono::steady_clock::now();

    auto params = makeResolvedProviderParams(cli, input);
    const auto pairwiseSetup = establishDirectPairMaskSeeds(cli.partyIdx,
                                                            cli.k,
                                                            cli.host,
                                                            cli.port,
                                                            cli.seed);
    params.pairMaskSeeds = pairwiseSetup.pairMaskSeeds;

    // Per-provider secret seed_i for the coefficient PRF r_{i,j} (Alg. 1 line 6).
    // Must stay local to this provider; never leaves the process and is never sent to the cloud.
    if (RAND_bytes(params.providerSecretSeed.data(),
                   static_cast<int>(params.providerSecretSeed.size())) != 1) {
        throw std::runtime_error("failed to sample provider coefficient seed via RAND_bytes");
    }
    params.providerHasSecretSeed = true;

    auto socket = TcpSocket::connectTo(cli.host, cli.port);
    sendHello(socket, cli.partyIdx, input.items.size(), params);

    DedupProtocol protocol(params);
    const auto primaryMaskBegin = std::chrono::steady_clock::now();
    const auto primaryMasks = protocol.precomputePrimaryMasks(cli.partyIdx);
    const auto primaryMaskEnd = std::chrono::steady_clock::now();
    const auto primaryEncodeBegin = std::chrono::steady_clock::now();
    const auto primaryTable = protocol.encodePrimary(cli.partyIdx, input.items, &primaryMasks);
    const auto primaryEncodeEnd = std::chrono::steady_clock::now();
    const auto primaryMaskMs = elapsedMilliseconds(primaryMaskBegin, primaryMaskEnd);
    const auto primaryEncodeMs = elapsedMilliseconds(primaryEncodeBegin, primaryEncodeEnd);

    sendKind(socket, MessageKind::ReadyOnline);
    expectKind(socket, MessageKind::StartOnline);

    sendKind(socket, MessageKind::PrimaryTable);
    sendBucketTable(socket, primaryTable, params.itemBits);

    const auto auxRequest = recvAuxiliaryControl(socket);
    std::size_t auxiliarySelected = 0;
    double auxiliaryMaskMs = 0.0;
    double auxiliaryCandidateScanMs = 0.0;
    double auxiliaryEncodeMs = 0.0;
    if (auxRequest.used) {
        auto auxParams = params;
        auxParams.auxiliaryBuckets = auxRequest.auxiliaryBuckets;
        DedupProtocol auxProtocol(auxParams);
        const auto auxiliaryMaskBegin = std::chrono::steady_clock::now();
        const auto auxiliaryMasks = auxProtocol.precomputeAuxiliaryMasks(cli.partyIdx,
                                                                        auxRequest.auxiliaryBuckets);
        const auto auxiliaryMaskEnd = std::chrono::steady_clock::now();
        auxiliaryMaskMs = elapsedMilliseconds(auxiliaryMaskBegin, auxiliaryMaskEnd);

        const auto candidateScanBegin = std::chrono::steady_clock::now();
        for (const auto& item : input.items) {
            if (auxProtocol.isAuxiliaryCandidate(item, auxRequest.unresolvedMap)) {
                ++auxiliarySelected;
            }
        }
        const auto candidateScanEnd = std::chrono::steady_clock::now();
        auxiliaryCandidateScanMs = elapsedMilliseconds(candidateScanBegin, candidateScanEnd);

        const auto auxiliaryEncodeBegin = std::chrono::steady_clock::now();
        const auto auxiliaryTable = auxProtocol.encodeAuxiliary(cli.partyIdx,
                                                                input.items,
                                                                auxRequest.unresolvedMap,
                                                                auxRequest.auxiliaryBuckets,
                                                                &auxiliaryMasks);
        const auto auxiliaryEncodeEnd = std::chrono::steady_clock::now();
        auxiliaryEncodeMs = elapsedMilliseconds(auxiliaryEncodeBegin, auxiliaryEncodeEnd);

        sendKind(socket, MessageKind::AuxiliaryTable);
        sendBucketTable(socket, auxiliaryTable, params.itemBits);
    }

    const auto done = recvDone(socket);
    const auto onlineEnd = std::chrono::steady_clock::now();
    const auto totalMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(onlineEnd - runBegin).count();

    std::cout << "role: provider\n";
    std::cout << "provider index: " << cli.partyIdx << "\n";
    std::cout << "total protocol time: " << totalMs << " ms\n";
    std::cout << "provider primary mask precompute time: " << primaryMaskMs << " ms\n";
    std::cout << "provider primary encode time: " << primaryEncodeMs << " ms\n";
    std::cout << "provider primary encoding total time: "
              << (primaryMaskMs + primaryEncodeMs) << " ms\n";
    std::cout << "hash functions d: " << params.hashCount << "\n";
    std::cout << "element bit length: " << params.itemBits << "\n";
    std::cout << "field modulus q: " << Field::modulus() << "\n";
    std::cout << "bucket logical wire size: " << bucketWireBits(params.itemBits) << " bits\n";
    std::cout << "primary buckets M1 sent: " << params.primaryBuckets << "\n";
    std::cout << "network profile: " << cli.networkProfile << "\n";
    std::cout << "network bandwidth cap: " << cli.bandwidthMbps << " Mbps\n";
    std::cout << "network one-way latency: " << cli.latencyMs << " ms/message\n";
    if (auxRequest.used) {
        std::cout << "auxiliary selected items: " << auxiliarySelected << "\n";
        std::cout << "auxiliary buckets M2 sent: " << auxRequest.auxiliaryBuckets << "\n";
        std::cout << "auxiliary request encoding: " << toString(auxRequest.encoding) << "\n";
        std::cout << "provider auxiliary mask precompute time: " << auxiliaryMaskMs << " ms\n";
        std::cout << "provider auxiliary candidate scan time: " << auxiliaryCandidateScanMs << " ms\n";
        std::cout << "provider auxiliary encode time: " << auxiliaryEncodeMs << " ms\n";
        std::cout << "provider auxiliary encoding total time: "
                  << (auxiliaryMaskMs + auxiliaryCandidateScanMs + auxiliaryEncodeMs) << " ms\n";
    } else {
        std::cout << "auxiliary round: skipped\n";
        std::cout << "provider auxiliary mask precompute time: 0 ms\n";
        std::cout << "provider auxiliary candidate scan time: 0 ms\n";
        std::cout << "provider auxiliary encode time: 0 ms\n";
        std::cout << "provider auxiliary encoding total time: 0 ms\n";
    }
    std::cout << "provider encoding total time: "
              << (primaryMaskMs + primaryEncodeMs +
                  auxiliaryMaskMs + auxiliaryCandidateScanMs + auxiliaryEncodeMs)
              << " ms\n";
    const auto providerCloudSent = socket.bytesSent();
    const auto providerCloudReceived = socket.bytesReceived();
    const auto providerCloudTotal = providerCloudSent + providerCloudReceived;
    const auto actualSent = pairwiseSetup.bytesSent + providerCloudSent;
    const auto actualReceived = pairwiseSetup.bytesReceived + providerCloudReceived;
    const auto actualTotal = actualSent + actualReceived;
    std::cout << "setup socket sent: " << formatBytes(pairwiseSetup.bytesSent) << "\n";
    std::cout << "setup socket received: " << formatBytes(pairwiseSetup.bytesReceived) << "\n";
    std::cout << "setup socket sent+received: " << formatBytes(pairwiseSetup.bytesTotal()) << "\n";
    std::cout << "provider-cloud socket sent: " << formatBytes(providerCloudSent) << "\n";
    std::cout << "provider-cloud socket received: " << formatBytes(providerCloudReceived) << "\n";
    std::cout << "provider-cloud socket sent+received: " << formatBytes(providerCloudTotal) << "\n";
    std::cout << "actual socket sent: " << formatBytes(actualSent) << "\n";
    std::cout << "actual socket received: " << formatBytes(actualReceived) << "\n";
    std::cout << "actual socket sent+received: " << formatBytes(actualTotal) << "\n";
    std::cout << "P" << (cli.partyIdx + 1) << " communication cost = "
              << std::fixed << std::setprecision(3)
              << static_cast<double>(actualTotal) / 1024.0 / 1024.0
              << " MB\n";
    std::cout << "cloud output size: " << done.outputSize << "\n";
    std::cout << (done.success ? "Success" : "Failure") << "\n";
    return done.success ? 0 : 2;
}

int runCloud(const Cli& cli)
{
    auto params = makeResolvedCloudParams(cli);

    std::vector<TcpSocket> sockets(params.providerCount);
    std::vector<unsigned char> seen(params.providerCount, 0);
    auto listener = TcpListener::bind(cli.port, static_cast<int>(params.providerCount));
    std::vector<Bucket> primarySum;
    if (params.primaryBuckets != 0) {
        primarySum.assign(params.primaryBuckets, Bucket{});
    }
    std::size_t totalProviderItems = 0;
    std::cout << "cloud listening on port: " << cli.port << "\n" << std::flush;
    for (std::size_t accepted = 0; accepted < params.providerCount; ++accepted) {
        auto socket = listener.accept();
        const auto hello = recvHello(socket);
        if (params.primaryBuckets == 0) {
            if (hello.primaryBuckets == 0) {
                throw std::runtime_error("provider declared zero primary buckets");
            }
            params.primaryBuckets = hello.primaryBuckets;
            primarySum.assign(params.primaryBuckets, Bucket{});
        }
        validateHello(hello, params);
        if (seen[hello.providerIdx] != 0) {
            throw std::runtime_error("duplicate provider connection");
        }
        seen[hello.providerIdx] = 1;
        totalProviderItems += hello.itemCount;
        sockets[hello.providerIdx] = std::move(socket);
    }

    const auto begin = std::chrono::steady_clock::now();
    for (std::size_t i = 0; i < params.providerCount; ++i) {
        expectKind(sockets[i], MessageKind::ReadyOnline);
    }
    const auto readyEnd = std::chrono::steady_clock::now();

    const auto startSignalBegin = std::chrono::steady_clock::now();
    for (auto& socket : sockets) {
        sendKind(socket, MessageKind::StartOnline);
    }
    const auto startSignalEnd = std::chrono::steady_clock::now();

    double primaryReceiveMs = 0.0;
    double primaryAggregateMs = 0.0;
    for (std::size_t i = 0; i < params.providerCount; ++i) {
        expectKind(sockets[i], MessageKind::PrimaryTable);
        const auto recvBegin = std::chrono::steady_clock::now();
        auto table = recvBucketTable(sockets[i], params.primaryBuckets, params.itemBits);
        const auto recvEnd = std::chrono::steady_clock::now();
        const auto aggregateBegin = std::chrono::steady_clock::now();
        addTableToSum(primarySum, table);
        const auto aggregateEnd = std::chrono::steady_clock::now();
        primaryReceiveMs += elapsedMilliseconds(recvBegin, recvEnd);
        primaryAggregateMs += elapsedMilliseconds(aggregateBegin, aggregateEnd);
    }

    DedupProtocol protocol(params);
    RunReport report;
    report.primaryBucketCount = params.primaryBuckets;

    const auto primaryPeelBegin = std::chrono::steady_clock::now();
    auto primaryDecoded = protocol.decode(std::move(primarySum),
                                          params.primaryBuckets,
                                          protocol.primaryHashSeed());
    const auto primaryPeelEnd = std::chrono::steady_clock::now();
    report.output = primaryDecoded.items;
    report.primaryUnresolvedBuckets = primaryDecoded.unresolvedBuckets;
    report.primaryPeeledCount = primaryDecoded.peeledCount;

    double auxiliaryRequestMs = 0.0;
    double auxiliaryReceiveMs = 0.0;
    double auxiliaryAggregateMs = 0.0;
    double auxiliaryPeelingMs = 0.0;
    if (primaryDecoded.unresolvedBuckets.empty()) {
        const auto noAuxBegin = std::chrono::steady_clock::now();
        for (auto& socket : sockets) {
            sendKind(socket, MessageKind::NoAuxiliary);
        }
        const auto noAuxEnd = std::chrono::steady_clock::now();
        auxiliaryRequestMs = elapsedMilliseconds(noAuxBegin, noAuxEnd);
    } else {
        report.auxiliaryUsed = true;

        report.auxiliarySizingItems = estimateAuxiliarySizingItems(totalProviderItems,
                                                                    params.hashCount,
                                                                    primaryDecoded.unresolvedBuckets.size());
        params.auxiliaryBuckets = protocol.effectiveAuxiliaryBuckets(report.auxiliarySizingItems);
        report.auxiliaryBucketCount = params.auxiliaryBuckets;

        const auto concreteEncoding = chooseAuxiliaryRequestEncoding(
            params.primaryBuckets,
            primaryDecoded.unresolvedBuckets.size());

        const auto auxRequestBegin = std::chrono::steady_clock::now();
        for (auto& socket : sockets) {
            sendAuxiliaryRequest(socket,
                                 params.primaryBuckets,
                                 params.auxiliaryBuckets,
                                 concreteEncoding,
                                 primaryDecoded.unresolvedBuckets);
        }
        const auto auxRequestEnd = std::chrono::steady_clock::now();
        auxiliaryRequestMs = elapsedMilliseconds(auxRequestBegin, auxRequestEnd);

        std::vector<Bucket> auxiliarySum(params.auxiliaryBuckets);
        for (std::size_t i = 0; i < params.providerCount; ++i) {
            expectKind(sockets[i], MessageKind::AuxiliaryTable);
            const auto recvBegin = std::chrono::steady_clock::now();
            auto table = recvBucketTable(sockets[i], params.auxiliaryBuckets, params.itemBits);
            const auto recvEnd = std::chrono::steady_clock::now();
            const auto aggregateBegin = std::chrono::steady_clock::now();
            addTableToSum(auxiliarySum, table);
            const auto aggregateEnd = std::chrono::steady_clock::now();
            auxiliaryReceiveMs += elapsedMilliseconds(recvBegin, recvEnd);
            auxiliaryAggregateMs += elapsedMilliseconds(aggregateBegin, aggregateEnd);
        }

        DedupProtocol auxiliaryProtocol(params);
        const auto auxiliaryPeelBegin = std::chrono::steady_clock::now();
        auto auxiliaryDecoded = auxiliaryProtocol.decode(std::move(auxiliarySum),
                                                        params.auxiliaryBuckets,
                                                        auxiliaryProtocol.auxiliaryHashSeed());
        const auto auxiliaryPeelEnd = std::chrono::steady_clock::now();
        auxiliaryPeelingMs = elapsedMilliseconds(auxiliaryPeelBegin, auxiliaryPeelEnd);

        report.output.insert(auxiliaryDecoded.items.begin(), auxiliaryDecoded.items.end());
        report.auxiliaryUnresolvedBuckets = auxiliaryDecoded.unresolvedBuckets;
        report.auxiliaryPeeledCount = auxiliaryDecoded.peeledCount;
    }

    const auto expectedUnion = expectedDemoUnionSize(cli);
    const auto cardinalityMatches = report.output.size() == expectedUnion;
    const auto success = report.success() && cardinalityMatches;
    const auto doneSendBegin = std::chrono::steady_clock::now();
    for (auto& socket : sockets) {
        sendDone(socket, success, report.output.size(), report.auxiliaryUnresolvedBuckets.size());
    }
    const auto doneSendEnd = std::chrono::steady_clock::now();

    const auto end = std::chrono::steady_clock::now();
    const auto totalMs = elapsedMilliseconds(begin, end);
    const auto readyWaitMs = elapsedMilliseconds(begin, readyEnd);
    const auto activeServerMs = totalMs - readyWaitMs;
    const auto startSignalMs = elapsedMilliseconds(startSignalBegin, startSignalEnd);
    const auto primaryPeelingMs = elapsedMilliseconds(primaryPeelBegin, primaryPeelEnd);
    const auto doneSendMs = elapsedMilliseconds(doneSendBegin, doneSendEnd);

    std::size_t actualSent = 0;
    std::size_t actualReceived = 0;
    for (const auto& socket : sockets) {
        actualSent += socket.bytesSent();
        actualReceived += socket.bytesReceived();
    }

    std::cout << "role: cloud\n";
    std::cout << "listen port: " << cli.port << "\n";
    printCloudSummary(cli, params, totalProviderItems);
    std::cout << "total protocol time: " << totalMs << " ms\n";
    std::cout << "cloud ready wait time: " << readyWaitMs << " ms\n";
    std::cout << "cloud active server time: " << activeServerMs << " ms\n";
    std::cout << "cloud start signal send time: " << startSignalMs << " ms\n";
    std::cout << "primary receive time: " << primaryReceiveMs << " ms\n";
    std::cout << "primary aggregation time: " << primaryAggregateMs << " ms\n";
    std::cout << "primary peeling time: " << primaryPeelingMs << " ms\n";
    std::cout << "auxiliary request send time: " << auxiliaryRequestMs << " ms\n";
    std::cout << "auxiliary receive time: " << auxiliaryReceiveMs << " ms\n";
    std::cout << "auxiliary aggregation time: " << auxiliaryAggregateMs << " ms\n";
    std::cout << "auxiliary peeling time: " << auxiliaryPeelingMs << " ms\n";
    std::cout << "cloud done send time: " << doneSendMs << " ms\n";
    std::cout << "primary buckets M1: " << report.primaryBucketCount << "\n";
    std::cout << "primary peeled items: " << report.primaryPeeledCount << "\n";
    std::cout << "primary unresolved buckets: " << report.primaryUnresolvedBuckets.size() << "\n";
    if (report.auxiliaryUsed) {
        std::cout << "auxiliary bucket sizing residual estimate: " << report.auxiliarySizingItems << "\n";
        std::cout << "auxiliary buckets M2: " << report.auxiliaryBucketCount << "\n";
        std::cout << "auxiliary peeled items: " << report.auxiliaryPeeledCount << "\n";
        std::cout << "auxiliary unresolved buckets: " << report.auxiliaryUnresolvedBuckets.size() << "\n";
    }
    std::cout << "decoded union size: " << report.output.size() << "\n";
    std::cout << "expected union size: " << expectedUnion << "\n";
    std::cout << "union cardinality check: " << (cardinalityMatches ? "matched" : "mismatch") << "\n";
    std::cout << "provider-cloud socket sent: " << formatBytes(actualSent) << "\n";
    std::cout << "provider-cloud socket received: " << formatBytes(actualReceived) << "\n";
    std::cout << "provider-cloud socket sent+received: " << formatBytes(actualSent + actualReceived) << "\n";
    std::cout << "actual socket sent: " << formatBytes(actualSent) << "\n";
    std::cout << "actual socket received: " << formatBytes(actualReceived) << "\n";
    std::cout << "actual socket sent+received: " << formatBytes(actualSent + actualReceived) << "\n";
    std::cout << "cloud communication cost = "
              << std::fixed << std::setprecision(3)
              << static_cast<double>(actualSent + actualReceived) / 1024.0 / 1024.0
              << " MB\n";
    std::cout << (success ? "Success" : "Failure") << "\n";

    return success ? 0 : 2;
}

} // namespace

int main(int argc, char** argv)
{
    try {
        auto cli = parseArgs(argc, argv);
        if (cli.help) {
            printHelp();
            return 0;
        }

        configureNetworkEmulation(cli.bandwidthMbps, cli.latencyMs);
        Field::configureElementBits(cli.bits);

        if (cli.role == Role::Provider) {
            return runProvider(cli);
        }
        return runCloud(cli);
    } catch (const std::exception& ex) {
        std::cerr << "error: " << ex.what() << "\n";
        return 1;
    }
}
