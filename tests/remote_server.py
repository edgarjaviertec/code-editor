"""Servidores SFTP, FTPS, FTP y FTP sin MLSD desechables, solo en 127.0.0.1.

    python3 tests/remote_server.py -- build/mac/tests/remote_test

Requiere pyftpdlib, pyopenssl, cryptography y asyncssh. Con EDITOR_TEST_PORTS=N usa puertos fijos
desde N (cuatro de control y veinte pasivos), para poder reenviarlos por SSH a otro equipo.
"""
import asyncio
import datetime
import ipaddress
import os
import subprocess
import sys
import tempfile
import threading

import asyncssh
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa
from cryptography.x509.oid import NameOID
from pyftpdlib.authorizers import DummyAuthorizer
from pyftpdlib.handlers import FTPHandler, TLS_FTPHandler
from pyftpdlib.ioloop import IOLoop
from pyftpdlib.servers import FTPServer

USER, PASSWORD, HOST = "prueba", "clave", "127.0.0.1"
base = int(os.environ.get("EDITOR_TEST_PORTS", "0"))
passive = range(base + 4, base + 24) if base else None


def certificate(folder):
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, HOST)])
    now = datetime.datetime.now(datetime.timezone.utc)
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
            .serial_number(x509.random_serial_number())
            .not_valid_before(now - datetime.timedelta(days=1)).not_valid_after(now + datetime.timedelta(days=1))
            .add_extension(x509.SubjectAlternativeName([x509.IPAddress(ipaddress.ip_address(HOST))]), False)
            .add_extension(x509.BasicConstraints(ca=True, path_length=None), True)
            .sign(key, hashes.SHA256()))
    cert_path, both_path = os.path.join(folder, "cert.pem"), os.path.join(folder, "both.pem")
    pem = cert.public_bytes(serialization.Encoding.PEM)
    with open(cert_path, "wb") as out:
        out.write(pem)
    with open(both_path, "wb") as out:
        out.write(pem + key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                          serialization.NoEncryption()))
    return cert_path, both_path


def ftp_server(number, root, handler_class, loop, **settings):
    authorizer = DummyAuthorizer()
    authorizer.add_user(USER, PASSWORD, root, perm="elradfmwMT")
    handler = type("Handler%d" % number, (handler_class,), dict(authorizer=authorizer, **settings))
    if passive:
        handler.passive_ports = passive
    server = FTPServer((HOST, base + number if base else 0), handler, ioloop=loop)
    return server.socket.getsockname()[1]


class Password(asyncssh.SSHServer):
    def begin_auth(self, username):
        return True

    def password_auth_supported(self):
        return True

    def validate_password(self, username, password):
        return username == USER and password == PASSWORD


async def main(command):
    with tempfile.TemporaryDirectory() as folder:
        roots = []
        for name in ("sftp", "ftps", "ftp", "ftplist"):
            roots.append(os.path.join(folder, name))
            os.mkdir(roots[-1])
        cert, both = certificate(folder)
        loop = IOLoop()
        without_mlsd = {key: value for key, value in FTPHandler.proto_cmds.items() if key not in ("MLSD", "MLST")}
        ports = {
            "FTPS": ftp_server(1, roots[1], TLS_FTPHandler, loop, certfile=both,
                               tls_control_required=True, tls_data_required=True),
            "FTP": ftp_server(2, roots[2], FTPHandler, loop),
            "FTPLIST": ftp_server(3, roots[3], FTPHandler, loop, proto_cmds=without_mlsd),
        }
        threading.Thread(target=loop.loop, daemon=True).start()
        sftp = await asyncssh.create_server(
            Password, HOST, base, server_host_keys=[asyncssh.generate_private_key("ssh-ed25519")],
            sftp_factory=lambda channel: asyncssh.SFTPServer(channel, chroot=roots[0]))
        ports["SFTP"] = sftp.sockets[0].getsockname()[1]
        env = dict(os.environ, EDITOR_TEST_CERTIFICATE=cert,
                   **{"EDITOR_TEST_" + name: str(port) for name, port in ports.items()})
        if command:
            process = await asyncio.create_subprocess_exec(*command, env=env)
            return await process.wait()
        with open(cert) as handle:
            print(" ".join("EDITOR_TEST_%s=%d" % item for item in ports.items()))
            print(handle.read(), flush=True)
        await asyncio.Event().wait()


if __name__ == "__main__":
    arguments = sys.argv[1:]
    if arguments[:1] == ["--"]:
        arguments = arguments[1:]
    sys.exit(asyncio.run(main(arguments)))
