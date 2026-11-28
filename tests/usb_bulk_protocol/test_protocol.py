"""Compile the production parser with a recording transfer allocator."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
component = root / "firmware/components/usbipdcpp"
source = (component / "usbipdcpp/src/protocol.cpp").read_text()
start = source.index("void UsbIpCommand::UsbIpCmdSubmit::from_socket(")
end = source.index("\narray_data_type<", start)
ownership = source[source.index("TransferHandle::TransferHandle("):
                   source.index("// ========== 其他协议实现")]
body = ownership + "\n" + source[start:end]
config = (component / "CMakeLists.txt").read_text()
expression = re.search(r'math\(EXPR USBIPDCPP_MAX_TRANSFER_BUFFER_SIZE "([0-9* ]+)"\)', config).group(1)
cap = 1
for term in expression.split("*"):
    cap *= int(term)
fixture = Path(__file__).with_name("protocol_fixture.cpp").read_text()
with tempfile.TemporaryDirectory(prefix="usbbridge-bulk-protocol-") as folder:
    test = Path(folder) / "protocol.cpp"
    test.write_text(fixture.replace("// PRODUCTION_PARSER", body))
    binary = Path(folder) / "protocol"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++23", "-pthread",
                    "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                    "-fsanitize=address,undefined", "-DASIO_STANDALONE",
                    f"-DUSBIPDCPP_MAX_TRANSFER_BUFFER_SIZE={cap}",
                    "-I" + str(component / "usbipdcpp/include"),
                    "-I" + str(root / "firmware/managed_components/espressif__asio/asio/asio/include"),
                    str(test), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=15)
