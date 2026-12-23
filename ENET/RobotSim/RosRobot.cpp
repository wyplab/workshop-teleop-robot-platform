#include "RobotSigClient.h"
#include <csignal>
#include <stdexcept>
#include <cv_bridge/cv_bridge.hpp>
#include <opencv2/imgproc.hpp>
#include <geometry_msgs/msg/twist.hpp>
#include <rclcpp/rclcpp.hpp>
#include <sensor_msgs/msg/image.hpp>
extern "C" {
#include <libavutil/frame.h>
}

namespace
{
volatile std::sig_atomic_t stopping = 0;
void requestStop(int) { stopping = 1; }

class RosRobot : public rclcpp::Node
{
public:
    RosRobot() : Node("teleop_robot")
    {
        RobotSigClient::Config cfg;
        cfg.code = declare_parameter<std::string>("device_code", "robot01");
        cfg.sig_ip = declare_parameter<std::string>("sig_ip", "127.0.0.1");
        const int port = declare_parameter<int>("sig_port", 6539);
        if (port <= 0 || port > 65535 || cfg.code.empty() || cfg.code.size() > 9)
            throw std::invalid_argument("invalid sig_port or device_code (1..9 bytes)");
        cfg.sig_port = static_cast<uint16_t>(port);
        cfg.rtmp_base = declare_parameter<std::string>("rtmp_base", cfg.rtmp_base);
        cfg.cmd_timeout_ms = declare_parameter<int>("cmd_timeout_ms", 500);
        cfg.video_timeout_ms = declare_parameter<int>("video_timeout_ms", 1000);
        if (cfg.cmd_timeout_ms <= 0 || cfg.video_timeout_ms <= 0)
            throw std::invalid_argument("timeouts must be positive");
        frame_timeout_ms_ = cfg.video_timeout_ms;

        base_ = create_publisher<Twist>("cmd_vel", 1);
        gimbal_ = create_publisher<Twist>("gimbal/cmd_vel", 1);
        camera_ = create_subscription<sensor_msgs::msg::Image>(
            "camera/image_raw", rclcpp::SensorDataQoS().keep_last(1),
            [this](sensor_msgs::msg::Image::ConstSharedPtr msg) {
                try
                {
                    auto frame = cv_bridge::toCvShare(msg, "bgr8");
                    if (frame->image.empty()) return;
                    std::lock_guard<std::mutex> lock(frame_mutex_);
                    pending_ = std::move(frame); // One pending frame, replace the oldest on overflow.
                    received_ms_ = NowMillis();
                }
                catch (const std::exception& e)
                {
                    RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000, "camera: %s", e.what());
                }
            });

        cfg.camera_frame = [this](AVFrame& target) { return takeFrame(target); };
        cfg.publish_motion = [this](const TeleopSafety::Output& cmd) {
            Twist base, gimbal;
            base.linear.x = cmd.linear;
            base.angular.z = cmd.angular;
            constexpr double radians = 0.017453292519943295;
            gimbal.angular.z = cmd.pan_rate * radians;
            gimbal.angular.y = cmd.tilt_rate * radians;
            base_->publish(base);
            gimbal_->publish(gimbal);
        };
        endpoint_.reset(new RobotSigClient(cfg));
        endpoint_->Start();
    }

private:
    using Twist = geometry_msgs::msg::Twist;
    bool takeFrame(AVFrame& target)
    {
        cv_bridge::CvImageConstPtr image;
        {
            std::lock_guard<std::mutex> lock(frame_mutex_);
            image.swap(pending_);
            if (!image || NowMillis() - received_ms_ > frame_timeout_ms_) return false;
        }
        try
        {
            cv::Mat scaled, i420;
            cv::resize(image->image, scaled, cv::Size(target.width, target.height));
            cv::cvtColor(scaled, i420, cv::COLOR_BGR2YUV_I420);
            const uint8_t* source = i420.ptr<uint8_t>();
            for (int plane = 0; plane < 3; ++plane)
            {
                const int width = plane == 0 ? target.width : target.width / 2;
                const int height = plane == 0 ? target.height : target.height / 2;
                for (int row = 0; row < height; ++row)
                {
                    std::memcpy(target.data[plane] + row * target.linesize[plane], source, width);
                    source += width;
                }
            }
            return true;
        }
        catch (const cv::Exception& e)
        {
            RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000, "image conversion: %s", e.what());
            return false;
        }
    }

    std::mutex frame_mutex_;
    cv_bridge::CvImageConstPtr pending_;
    int64_t received_ms_ = 0;
    int64_t frame_timeout_ms_ = 1000;
    rclcpp::Publisher<Twist>::SharedPtr base_, gimbal_;
    rclcpp::Subscription<sensor_msgs::msg::Image>::SharedPtr camera_;
    // Destroy/join endpoint workers before releasing publishers or frame storage.
    std::unique_ptr<RobotSigClient> endpoint_;
};
}

int main(int argc, char** argv)
{
    std::signal(SIGPIPE, SIG_IGN);
    std::signal(SIGINT, requestStop);
    std::signal(SIGTERM, requestStop);
    rclcpp::init(argc, argv, rclcpp::InitOptions(), rclcpp::SignalHandlerOptions::None);
    {
        auto robot = std::make_shared<RosRobot>();
        rclcpp::executors::SingleThreadedExecutor executor;
        executor.add_node(robot);
        while (!stopping && rclcpp::ok())
            executor.spin_once(std::chrono::milliseconds(50));
    }
    rclcpp::shutdown();
}
