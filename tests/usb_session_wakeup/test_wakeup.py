"""Compile unchanged production queue methods with an observable wait boundary.

The fixture replaces only surrounding Session dependencies. A condition-variable
wrapper reports a false predicate before doing the real wait, letting tests
distinguish waiting from returning without timing-dependent sleeps or stress.
"""
import os
from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[2]
source = (root / "firmware/components/usbipdcpp/usbipdcpp/src/Session.cpp").read_text()


def method(signature, following_signature):
    start = source.index(signature)
    end = source.index(following_signature, start + len(signature))
    return source[start:end]


methods = "\n".join([
    method("void usbipdcpp::Session::enqueue_ret_submit(",
           "void usbipdcpp::Session::enqueue_ret_unlink("),
    method("void usbipdcpp::Session::wakeup_sender()",
           "void usbipdcpp::Session::submit_ret_unlink("),
    method("std::optional<usbipdcpp::UsbIpResponse::RetVariant> usbipdcpp::Session::sender_get_data(",
           "void usbipdcpp::Session::receiver("),
])
fixture = Path(__file__).with_name("wakeup_fixture.cpp").read_text()
with tempfile.TemporaryDirectory(prefix="usbbridge-wakeup-") as folder:
    test = Path(folder) / "wakeup.cpp"
    test.write_text(fixture.replace("// PRODUCTION_METHODS", methods))
    binary = Path(folder) / "wakeup"
    subprocess.run([os.environ.get("CXX", "c++"), "-std=c++20", "-pthread",
                    "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                    "-fsanitize=address,undefined", "-I" + str(root / "firmware/components/usbipdcpp/usbipdcpp/include"),
                    str(test), "-o", str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=10)
