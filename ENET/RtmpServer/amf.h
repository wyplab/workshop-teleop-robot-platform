#ifndef _AMF_H_
#define _AMF_H_

//
// 职责边界（与 ECloudAssistant/Pusher/rtmp/ 同源实现）：本目录是服务端
// （RtmpSvr 的会话分发）所用 RTMP 协议栈；发布端在客户端 Pusher/rtmp 独立实现。
// amf / RtmpChunk / RtmpHandshake 两端语义一致（已逐行核对，差异仅为各自的
// Net 缓冲层 include 路径）；本目录注释更完整，加固逻辑双向回移。
// 见根 README「RTMP 双端实现说明」。
#include <string>
#include <memory>
#include <map>
#include <unordered_map>

// 对应 RTMP 消息中不同数据的标识
// 定义 AMF0 协议规范 中的所有数据类型标识（1 字节），用于在二进制数据中标记后续数据的类型。
typedef enum
{ 
	AMF0_NUMBER = 0,	// 数字（double）
	AMF0_BOOLEAN, 	// 布尔值	
	AMF0_STRING, 
	AMF0_OBJECT,
	AMF0_MOVIECLIP,		/* reserved, not used */
	AMF0_NULL, 
	AMF0_UNDEFINED, 
	AMF0_REFERENCE, 
	AMF0_ECMA_ARRAY, 
	AMF0_OBJECT_END,
	AMF0_STRICT_ARRAY, 
	AMF0_DATE, 
	AMF0_LONG_STRING, 
	AMF0_UNSUPPORTED,
	AMF0_RECORDSET,		/* reserved, not used */
	AMF0_XML_DOC, 
	AMF0_TYPED_OBJECT,
	AMF0_AVMPLUS,		/* switch to AMF3 */
	AMF0_INVALID = 0xff
} AMF0DataType;
    

// 自定义AMF对象类型枚举 ，用于表示解码后的数据类型：
// 仅包含三种基础类型（数字、布尔、字符串），说明当前实现主要处理这三类核心数据（复杂类型如数组、日期等可能未完全支持）。
typedef enum
{
	AMF_NUMBER,
	AMF_BOOLEAN,
	AMF_STRING,
} AmfObjectType;


// 作为内存中存储 AMF 数据的 “容器”，将数据值与类型绑定，方便编解码和业务逻辑处理。
/*
type：表明当前存储的数据类型
三个值字段：根据type来存储对应的值
*/
struct AmfObject
{  
	AmfObjectType type;   // 数据类型（AMF_STRING, AMF_NUMBER, AMF_BOOLEAN）

	std::string amf_string;
	double amf_number;
	bool amf_boolean;    

	AmfObject()
		: type(AMF_NUMBER)
		, amf_number(0.0)
		, amf_boolean(false)
	{
	}

	AmfObject(std::string str)
		: type(AMF_STRING)
		, amf_string(str)
		, amf_number(0.0)
		, amf_boolean(false)
	{
	}

	AmfObject(double number)
		: type(AMF_NUMBER)
		, amf_number(number)
		, amf_boolean(false)
	{
	}

	explicit AmfObject(bool boolean)
		: type(AMF_BOOLEAN)
		, amf_number(0.0)
		, amf_boolean(boolean)
	{
	}
};

// AMF对象集合
/*
字符串键 + AmfObject值 的键值对集合
例如连接命令中的各个参数就是以这种形式存储的（见笔记部分）
{ "app": "live", "tcUrl": "rtmp://xxx" }

*/
typedef std::unordered_map<std::string, AmfObject> AmfObjects;

// 编解码类接口
// 负责将 AMF 格式的二进制数据解码为 AmfObject 或 AmfObjects，供业务逻辑读取。
class AmfDecoder
{
public:    
	/* n: 解码次数 */
	// 入口方法,根据类型标识调用对应的解码函数
    int decode(const char *data, int size, int n=-1);

    void reset()
    {
        m_obj.amf_string = "";
        m_obj.amf_number = 0;
        m_objs.clear();
    }
	// getString()/getNumber() 等获取解析后的基础数据
    std::string getString() const
    { return m_obj.amf_string; }

    double getNumber() const
    { return m_obj.amf_number; }

    bool hasObject(std::string key) const
    { return (m_objs.find(key) != m_objs.end()); }

    AmfObject getObject(std::string key) 
    { return m_objs[key]; }

    AmfObject getObject()  // 获取单个解码的结果
    { return m_obj; }

    AmfObjects getObjects() // 获取对象 / 数组解码结果.
    { return m_objs; }
    
private:
	// 静态函数：解码布尔值、数字、字符串、对象（核心解码逻辑）
    static int decodeBoolean(const char *data, int size, bool& amf_boolean);
    static int decodeNumber(const char *data, int size, double& amf_number);
    static int decodeString(const char *data, int size, std::string& amf_string);
    static int decodeObject(const char *data, int size, AmfObjects& amf_objs);
	// 静态函数：解码固定长度整数（大端序，AMF 协议使用大端存储）
    static uint16_t decodeInt16(const char *data, int size);
    static uint32_t decodeInt24(const char *data, int size);
    static uint32_t decodeInt32(const char *data, int size);

	// 成员变量：存储当前解码的单个对象和对象集合
    AmfObject m_obj;  // 单个解码结果
    AmfObjects m_objs;    // 键值对集合
};


class AmfEncoder
{
public:
	AmfEncoder(uint32_t size = 1024);  // 构造函数，初始化缓冲区
	virtual ~AmfEncoder();             // 析构函数，智能指针自动释放内存
     
	void reset()
	{
		m_index = 0;
	}
     
	std::shared_ptr<char> data()   // 获取编码后的数据缓冲区
	{
		return m_data;
	}

	uint32_t size() const   // 获取编码后的字节长度
	{
		return m_index;
	}
     
	void encodeString(const char* str, int len, bool isObject=true);
	void encodeNumber(double value);
	void encodeBoolean(int value);
	void encodeObjects(AmfObjects& objs);
	void encodeECMA(AmfObjects& objs);
     
private:
	void encodeInt8(int8_t value);
	void encodeInt16(int16_t value);
	void encodeInt24(int32_t value);
	void encodeInt32(int32_t value); 
	void realloc(uint32_t size);

	std::shared_ptr<char> m_data;     // 缓冲区（智能指针管理内存） 
	uint32_t m_size  = 0;             // 缓冲区总大小
	uint32_t m_index = 0;             // 当前写入位置（偏移量）
};
#endif
