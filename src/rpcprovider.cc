#include "rpcprovider.h"
#include "mprpcapplication.h"
#include "rpcheader.pb.h"
#include "logger.h"
#include "zookeeperutil.h"


// 框架提供给外部使用的，发布方法的接口
void RpcProvider::NotifyService(google::protobuf::Service *service)
{
    ServiceInfo service_info;
    
    const google::protobuf::ServiceDescriptor *pserviceDesc = service->GetDescriptor();
    // 获取服务的名字
    //std::string service_name = std::string(pserviceDesc->name());
    std::string service_name(pserviceDesc->name());

    //std::string_view service_name_view = pserviceDesc->name();
    //std::string service_name(service_name_view.data(), service_name_view.size());
    // 获取服务对象service的方法数量
    int methodCnt = pserviceDesc->method_count();

    //std::cout << "[RpcProvider]: service_name: " << service_name <<std::endl;
    LOG_INFO("service_name:%s", service_name.c_str());

    for(int i = 0; i < methodCnt; ++i)
    {
        // 获取服务对象指定下标的服务方法的描述（抽象描述）
        const google::protobuf::MethodDescriptor* pmethodDesc = pserviceDesc->method(i);
        std::string method_name(pmethodDesc->name());
        service_info.m_methodMap.insert({method_name, pmethodDesc});

        //std::cout << "[RpcProvider]: method_name: "<< method_mane <<std::endl;
        LOG_INFO("method_name:%s", method_name.c_str());
    }
    service_info.m_service = service;
    m_serviceMap.insert({service_name, service_info});
}

void RpcProvider::Run()
{
    std::string ip = MprpcApplication::GetInstance().GetConfig().Load("rpcserverip");
    uint16_t port = atoi(MprpcApplication::GetInstance().GetConfig().Load("rpcserverport").c_str());
    muduo::net::InetAddress address(ip, port);

    muduo::net::TcpServer server(&m_eventLoop, address, "RpcProvider");
    // 绑定链接回调和消息读写回调方法
    server.setConnectionCallback(std::bind(&RpcProvider::OnConnection, this, std::placeholders::_1));
    server.setMessageCallback(std::bind(&RpcProvider::OnMessage, this, std::placeholders::_1,
                                    std::placeholders::_2, std::placeholders::_3));
    // 设置线程数量
    server.setThreadNum(4);

    // 把当前rpc节点上要发布的服务全部注册到zk上面, 让rpc client可以从zk上发现服务
    ZkClient zkCli;
    zkCli.Start();
    for(auto &sp :m_serviceMap)
    {
        std::string service_path = "/" + sp.first;
        zkCli.Create(service_path.c_str(), nullptr, 0);
        for(auto &mp : sp.second.m_methodMap)
        {
            std::string method_path  = service_path + "/" +mp.first;
            char method_path_data[128] = {0};
            sprintf(method_path_data, "%s:%d", ip.c_str(), port);       //ZOO_EPHEMERAL 临时节点
            zkCli.Create(method_path.c_str(), method_path_data, strlen(method_path_data), ZOO_EPHEMERAL);
        }
    }

    std::cout << "RpcProvider start service at ip:"<< ip <<" port:"<< port <<std::endl;

    //启动网络服务
    server.start();
    m_eventLoop.loop();
}

// 新的socket链接回调
void RpcProvider::OnConnection(const muduo::net::TcpConnectionPtr &conn)
{
    if(!conn->connected())
    {
        conn->shutdown();
    }
}

// 已建立链接用户的读写事件回调
void RpcProvider::OnMessage(const muduo::net::TcpConnectionPtr &conn, 
                            muduo::net::Buffer *buffer, 
                            muduo::Timestamp)
{
    // 网络上接收的远程rpc调用请求的字符流
    std::string recv_buf = buffer->retrieveAllAsString();

    // 从字节流中读取前4字节内容(前四个字节代表头部长度)
    uint32_t header_size = 0;
    recv_buf.copy((char*)&header_size, 4, 0);

    // 根据header_sizr 读取数据头的原始字符流
    std::string rpc_header_str = recv_buf.substr(4, header_size);
    mprpc::RpcHeader rpcHeader;
    std::string service_name;
    std::string method_name;
    uint32_t args_size;
    if(rpcHeader.ParseFromString(rpc_header_str))
    {
        // 数据头反序列化成功
        service_name = rpcHeader.service_name();
        method_name = rpcHeader.method_name();
        args_size = rpcHeader.args_size();
    }
    else
    {
        // 数据头反序列化失败
        std::cout << "rpc_header_str: " << rpc_header_str << " pares error!" <<std::endl;
        return;
    }

    // rpc方法参数
    std::string args_str = recv_buf.substr(4 + header_size, args_size);

    std::cout <<"[rpcprovider]: header_size: "<< header_size << std::endl;
    std::cout <<"[rpcprovider]: rpc_header_str: "<< rpc_header_str << std::endl;
    std::cout <<"[rpcprovider]: service_name: "<< service_name << std::endl;
    std::cout <<"[rpcprovider]: method_name: "<< method_name << std::endl;
    std::cout <<"[rpcprovider]: args_str: "<< args_str << std::endl;

    // 获取service对象和method对象
    auto it = m_serviceMap.find(service_name);
    if(it == m_serviceMap.end())
    {
        std::cout << service_name << " is not exist!" << std::endl;
        return;
    }

    auto mit = it ->second.m_methodMap.find(method_name);
    if(mit == it->second.m_methodMap.end())
    {
        std::cout << service_name <<" : " << method_name <<" is not exist!" << std::endl;
        return;
    }

    google::protobuf::Service *service = it->second.m_service;  //获取service对象
    const google::protobuf::MethodDescriptor *method = mit->second;//method对象

    // 处理args_str，生成request和response参数
    google::protobuf::Message *request = service->GetRequestPrototype(method).New();

    if(!request->ParseFromString(args_str))
    {
        std::cout << "request parse error, content: " << args_str << std::endl;
        return;
    }
    google::protobuf::Message *response = service->GetResponsePrototype(method).New();

    // 绑定一个Closure的回调函数
    google::protobuf::Closure *done = 
        google::protobuf::NewCallback<RpcProvider, const muduo::net::TcpConnectionPtr&, \
            google::protobuf::Message *>(this, &RpcProvider::SendRpcResponse, conn, response);
    // 调用当前节点的rpc方法
    service->CallMethod(method, nullptr, request, response, done);
}

// Closure 的回调操作， 用于序列化rpc的响应和网络发送
void RpcProvider::SendRpcResponse(const muduo::net::TcpConnectionPtr &conn, 
                                    google::protobuf::Message *response)
{
    std::string response_str;
    if(response->SerializePartialToString(&response_str))
    {
        conn->send(response_str);
    }
    else
    {
        std::cout << "serialize response_str error!"<<std::endl;
    }
    conn->shutdown(); //rpcprovider主动断开连接
}