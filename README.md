### 环境配置
#### 1、安装protobuf
```
sudo apt-get install g++ git bazel
#bazel安装不上可以使用cmake
#在github源代码下载地址：
git clone https://github.com/protocolbuffers/protobuf.git
cd protobuf
mkdir build && cd build
cmake .. -Dprotobuf_BUILD_TESTS=OFF
make -j$(nproc)
sudo make install
protoc --version
```