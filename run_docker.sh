## build
docker build -t xv6-ubuntu24-rv .

## rundocker
docker run --rm -it \
  --user "$(id -u)":"$(id -g)" \
  -v "$(pwd)":/work \
  -w /work \
  xv6-ubuntu24-rv bash