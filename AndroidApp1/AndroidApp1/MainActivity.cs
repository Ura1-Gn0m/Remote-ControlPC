using Android.App;
using Android.OS;
using Android.Widget;
using Android.Views;
using Android.Graphics;
using Android.Graphics.Drawables;
using System;
using System.IO;
using System.Net.Sockets;
using System.Text;
using System.Threading.Tasks;

namespace AndroidApp1
{
    [Activity(Label = "Control Hub", MainLauncher = true, Theme = "@android:style/Theme.DeviceDefault.NoActionBar")]
    public class MainActivity : Activity
    {
        private const string PcIpAddress = "10.11.32.122";
        private const int PcPort = 8888;
        private bool isStreaming = false;
        private ImageView screenView;

        protected override void OnCreate(Bundle savedInstanceState)
        {
            base.OnCreate(savedInstanceState);
            ShowMainMenu();
        }

        // ЭКРАН 1: Главное меню выбора режима
        private void ShowMainMenu()
        {
            isStreaming = false;

            LinearLayout layout = new LinearLayout(this) { Orientation = Orientation.Vertical };
            layout.SetGravity(GravityFlags.Center);
            layout.SetBackgroundColor(Color.ParseColor("#0F172A"));
            layout.SetPadding(60, 60, 60, 60);

            TextView title = new TextView(this) { Text = "ВЫБЕРИТЕ РЕЖИМ", TextSize = 24, Gravity = GravityFlags.CenterHorizontal };
            title.SetTextColor(Color.ParseColor("#38BDF8"));
            title.SetPadding(0, 0, 0, 80);
            layout.AddView(title);

            // Кнопка перехода к обычному пульту
            Button btnButtons = CreateMenuButton("🎛️  Кнопочный пульт");
            btnButtons.Click += (s, e) => ShowButtonsMenu();
            layout.AddView(btnButtons);

            // Кнопка перехода к трансляции экрана
            Button btnScreen = CreateMenuButton("📺  Демонстрация экрана");
            btnScreen.Click += (s, e) => ShowScreenStream();
            layout.AddView(btnScreen);

            SetContentView(layout);
        }

        // ЭКРАН 2: Обычное меню с кнопками
        private void ShowButtonsMenu()
        {
            LinearLayout layout = new LinearLayout(this) { Orientation = Orientation.Vertical };
            layout.SetGravity(GravityFlags.CenterHorizontal);
            layout.SetBackgroundColor(Color.ParseColor("#0F172A"));
            layout.SetPadding(60, 80, 60, 60);

            // Кнопка назад в главное меню
            Button btnBack = new Button(this) { Text = "⬅️ Назад", TransformationMethod = null };
            btnBack.Click += (s, e) => ShowMainMenu();
            layout.AddView(btnBack);

            AddModernButton(layout, " Balm 🖱️ Клик мыши", "CLICK", "#1E293B", "#38BDF8");
            AddModernButton(layout, "🧮 Открыть Калькулятор", "RUN:Калькулятор", "#1E293B", "#38BDF8");
            AddModernButton(layout, "📝 Открыть Блокнот", "RUN:Блокнот", "#1E293B", "#38BDF8");
            AddModernButton(layout, "🛑 ВЫКЛЮЧИТЬ ПК", "POWER_OFF", "#EF4444", "#FFFFFF");

            SetContentView(layout);
        }

        // ЭКРАН 3: Режим демонстрации экрана
        private void ShowScreenStream()
        {
            isStreaming = true;

            LinearLayout layout = new LinearLayout(this) { Orientation = Orientation.Vertical };
            layout.SetBackgroundColor(Color.Black);

            Button btnBack = new Button(this) { Text = "⬅️ Выйти из трансляции", TransformationMethod = null };
            btnBack.Click += (s, e) => ShowMainMenu();
            layout.AddView(btnBack);

            // Элемент, который будет отображать картинку рабочего стола ПК
            screenView = new ImageView(this);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MatchParent, ViewGroup.LayoutParams.MatchParent);
            screenView.LayoutParameters = lp;
            layout.AddView(screenView);

            SetContentView(layout);

            // Запускаем фоновую задачу бесконечного обновления экрана
            Task.Run(() => StartScreenUpdateLoop());
        }

        // Цикл постоянного запроса скриншотов у ПК
        private async Task StartScreenUpdateLoop()
        {
            try
            {
                using (TcpClient client = new TcpClient())
                {
                    // Отключаем задержки на стороне телефона
                    client.NoDelay = true;

                    // Задаем очень маленький буфер, чтобы старые кадры физически не могли там копиться
                    client.ReceiveBufferSize = 65535;

                    await client.ConnectAsync(PcIpAddress, PcPort);
                    using (NetworkStream stream = client.GetStream())
                    {
                        byte[] cmd = Encoding.UTF8.GetBytes("GET_SCREEN");
                        await stream.WriteAsync(cmd, 0, cmd.Length);

                        byte[] sizeBuffer = new byte[4];
                        Bitmap oldBmp = null; // Переменная для очистки старой графики

                        while (isStreaming)
                        {
                            int sizeBytesRead = 0;
                            while (sizeBytesRead < 4)
                            {
                                int r = await stream.ReadAsync(sizeBuffer, sizeBytesRead, 4 - sizeBytesRead);
                                if (r <= 0) return;
                                sizeBytesRead += r;
                            }
                            int imageSize = BitConverter.ToInt32(sizeBuffer, 0);

                            if (imageSize <= 0 || imageSize > 10000000) continue;

                            byte[] imgBuffer = new byte[imageSize];
                            int readTotal = 0;
                            while (readTotal < imageSize)
                            {
                                int read = await stream.ReadAsync(imgBuffer, readTotal, imageSize - readTotal);
                                if (read <= 0) return;
                                readTotal += read;
                            }

                            // ОПТИМИЗАЦИЯ: Декодируем с параметром быстрой обработки (InPurgeable)
                            BitmapFactory.Options options = new BitmapFactory.Options
                            {
                                InSampleSize = 1, // 1 = оригинальное качество. Если поставить 2 — разрешение упадет вдвое, но скорость вырастет в 4 раза!
                                InPreferredConfig = Bitmap.Config.Rgb565 // Используем 16-битный цвет вместо 32-битного (экономит 50% памяти процессора)
                            };

                            Bitmap bmp = BitmapFactory.DecodeByteArray(imgBuffer, 0, imgBuffer.Length, options);

                            if (bmp != null)
                            {
                                RunOnUiThread(() => {
                                    screenView.SetImageBitmap(bmp);

                                    // Моментально удаляем старый кадр из памяти Android, чтобы не было утечки и задержек
                                    if (oldBmp != null && !oldBmp.IsRecycled)
                                    {
                                        oldBmp.Recycle();
                                    }
                                    oldBmp = bmp;
                                });
                            }
                        }
                    }
                }
            }
            catch (Exception) { /* Игнорируем сетевые ошибки */ }
        }

        // Вспомогательные методы дизайна (сокращенные версии прошлых шагов)
        private Button CreateMenuButton(string text)
        {
            Button btn = new Button(this) { Text = text, TextSize = 18, TransformationMethod = null };
            btn.SetTextColor(Color.White);
            GradientDrawable shape = new GradientDrawable();
            shape.SetCornerRadius(30);
            shape.SetColor(Color.ParseColor("#1E293B"));
            shape.SetStroke(3, Color.ParseColor("#38BDF8"));
            btn.Background = shape;
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MatchParent, 180);
            lp.SetMargins(0, 30, 0, 30);
            btn.LayoutParameters = lp;
            return btn;
        }

        private void AddModernButton(LinearLayout layout, string text, string command, string bgHex, string textHex)
        {
            Button btn = new Button(this) { Text = text, TextSize = 16, TransformationMethod = null };
            btn.SetTextColor(Color.ParseColor(textHex));
            GradientDrawable shape = new GradientDrawable();
            shape.SetCornerRadius(25);
            shape.SetColor(Color.ParseColor(bgHex));
            btn.Background = shape;
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MatchParent, 140);
            lp.SetMargins(0, 15, 0, 15);
            btn.LayoutParameters = lp;

            btn.Click += async (s, e) => {
                try
                {
                    using (TcpClient client = new TcpClient())
                    {
                        await client.ConnectAsync(PcIpAddress, PcPort);
                        byte[] data = Encoding.UTF8.GetBytes(command);
                        using (NetworkStream stream = client.GetStream())
                        {
                            await stream.WriteAsync(data, 0, data.Length);
                        }
                    }
                }
                catch (Exception) { }
            };
            layout.AddView(btn);
        }
    }
}