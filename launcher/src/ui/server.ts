/** What tells one server from another, as the back end has it (`vault::server_key`): `<host>:<port>` in lower case, for each way of writing the address. */
export function serverKey(address: string): string {
  const [, web, host, port] = /^(ws:\/\/)?([^:/]*):?(\d*)/.exec(address.trim().toLowerCase())!;
  return `${host}:${port || (web ? 80 : 31313)}`;
}
