#include "usbipdcpp/DeviceHandler/TransferOperator.h"
#include "usbipdcpp/protocol.h"
#include <future>
#include <iostream>
#include <stdexcept>

namespace spdlog { template<class... T> void warn(T&&...) {} }
using namespace usbipdcpp;
const char* TransferErrorCategory::name() const noexcept { return "protocol-test"; }
std::string TransferErrorCategory::message(int) const { return "protocol-test error"; }

class RecordingOperator : public TransferOperator {
public:
    unsigned allocations = 0, frees = 0;
    void* alloc_transfer_handle(std::size_t n, int iso, const UsbIpHeaderBasic&, const SetupPacket&) override {
        if (iso) throw std::runtime_error("unexpected ISO");
        ++allocations;
        return new std::vector<std::uint8_t>(n);
    }
    void free_transfer_handle(void* handle) override {
        ++frees;
        delete static_cast<std::vector<std::uint8_t>*>(handle);
    }
    std::size_t get_actual_length(void* handle) override {
        return static_cast<std::vector<std::uint8_t>*>(handle)->size();
    }
    bool transfer_is_in(void*) override { return true; }
    UsbIpIsoPacketDescriptor get_iso_descriptor(void*, int) override { return {}; }
    void set_iso_descriptor(void*, int, const UsbIpIsoPacketDescriptor&) override {}
    void recv_transfer_data(void* handle, asio::ip::tcp::socket& socket,
                            std::size_t n, std::error_code& ec) override {
        auto& bytes = *static_cast<std::vector<std::uint8_t>*>(handle);
        if (n > bytes.size()) throw std::runtime_error("parser exceeded allocation");
        if (n) asio::read(socket, asio::buffer(bytes.data(), n), ec);
    }
    void send_transfer_data(void*, asio::ip::tcp::socket&, std::size_t, std::error_code&) override {}
};

// PRODUCTION_PARSER

static void check(std::uint32_t size, bool in, bool accept) {
    RecordingOperator op;
    asio::io_context io;
    asio::ip::tcp::acceptor listener(io, {asio::ip::address_v4::loopback(), 0});
    auto client = std::async(std::launch::async, [&] {
        asio::ip::tcp::socket socket(io);
        socket.connect(listener.local_endpoint());
        std::array<std::uint8_t, 44> header{};
        auto put = [&](std::size_t offset, std::uint32_t value) {
            for (int i=0; i<4; ++i) header[offset+i] = value >> ((3-i)*8);
        };
        // from_socket starts after command: seq/devid/direction/endpoint,
        // flags/length/start_frame/packets/interval/setup.
        put(0, 77); put(4, 0x10001); put(8, in ? 1 : 0); put(12, 1);
        put(20, size); put(28, 0xffffffff);
        asio::write(socket, asio::buffer(header));
        if (!in && accept) {
            std::vector<std::uint8_t> bytes(size);
            for (std::size_t i=0; i<bytes.size(); ++i) bytes[i] = (i*31+7)&0xff;
            asio::write(socket, asio::buffer(bytes));
        }
    });
    auto server = listener.accept();
    bool accepted = false;
    {
        UsbIpCommand::UsbIpCmdSubmit command;
        command.transfer.set_operator(&op);
        try {
            command.from_socket(server);
            accepted = true;
            if (command.header.seqnum != 77 || command.transfer_buffer_length != size ||
                command.number_of_packets != 0xffffffff || !command.transfer)
                throw std::runtime_error("request fields were not preserved");
            if (!in) {
                const auto& bytes = *static_cast<std::vector<std::uint8_t>*>(command.transfer.get());
                for (std::size_t i=0; i<bytes.size(); ++i)
                    if (bytes[i] != ((i*31+7)&0xff)) throw std::runtime_error("OUT data changed");
            }
        } catch (const std::system_error&) {
            if (accept) throw;
        }
    }
    client.get();
    if (accepted != accept || op.allocations != (accept ? 1u : 0u) || op.frees != op.allocations)
        throw std::runtime_error("request admission or ownership was incorrect");
}

int main() {
    check(65536, true, true);
    check(65536, false, true);
    check(1024*1024, true, true);
    check(1024*1024+1, true, false);
    std::cout << "PASS: production parser accepts 64 KiB IN/OUT and 1 MiB, rejects overflow before allocation\n";
}
