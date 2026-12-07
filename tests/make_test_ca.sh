#!/usr/bin/env bash
# A throwaway certificate authority and a certificate for "localhost" signed by it, for the local test relay and
# broker. The game trusts the authority only when told to (SSL_CERT_FILE=DIR/ca.pem), and certificates are
# checked exactly as with the public servers. usage: tests/make_test_ca.sh DIR
set -eu
D=$1
mkdir -p "$D"
cd "$D"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -keyout ca.key -out ca.pem -days 2 \
  -subj "/CN=Trivox test authority" -addext "basicConstraints=critical,CA:TRUE" \
  -addext "keyUsage=critical,keyCertSign,cRLSign" 2>/dev/null
openssl req -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -keyout server.key -out server.csr \
  -subj "/CN=localhost" 2>/dev/null
printf "subjectAltName=DNS:localhost,IP:127.0.0.1\nextendedKeyUsage=serverAuth\nbasicConstraints=CA:FALSE\n" > ext.cnf
openssl x509 -req -in server.csr -CA ca.pem -CAkey ca.key -CAcreateserial -out server.pem -days 2 -extfile ext.cnf 2>/dev/null
# a second authority nobody trusts, for checking that its certificates are refused
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -keyout other.key -out other.pem -days 2 \
  -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" 2>/dev/null
# signed by the trusted authority, but for another name
openssl req -newkey ec -pkeyopt ec_paramgen_curve:prime256v1 -nodes -keyout wrongname.key -out wrongname.csr \
  -subj "/CN=elsewhere.test" 2>/dev/null
printf "subjectAltName=DNS:elsewhere.test\nextendedKeyUsage=serverAuth\nbasicConstraints=CA:FALSE\n" > ext2.cnf
openssl x509 -req -in wrongname.csr -CA ca.pem -CAkey ca.key -CAcreateserial -out wrongname.pem -days 2 -extfile ext2.cnf 2>/dev/null
rm -f server.csr wrongname.csr ext.cnf ext2.cnf ca.srl
